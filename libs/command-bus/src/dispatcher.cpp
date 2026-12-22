// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/cmd/bus.h>
#include <supple/diagctx/commands.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <iterator>
#include <map>
#include "bus_detail.h"

namespace supple::cmd {
namespace {
diagctx::CommandOrigin breadcrumbOrigin(Origin::Type type) {
    switch (type) {
        case Origin::Type::Ui:
            return diagctx::CommandOrigin::Ui;
        case Origin::Type::Lua:
            return diagctx::CommandOrigin::Script;
        case Origin::Type::Mcp:
            return diagctx::CommandOrigin::Mcp;
        case Origin::Type::Rpc:
            return diagctx::CommandOrigin::Rpc;
        case Origin::Type::Test:
            return diagctx::CommandOrigin::Test;
        case Origin::Type::Internal:
            return diagctx::CommandOrigin::Internal;
        case Origin::Type::Agent:
            return diagctx::CommandOrigin::Agent;
    }
    return diagctx::CommandOrigin::Internal;
}

std::string pointerPrefix(std::string_view prefix, std::string_view path) {
    // Only JSON pointers nest; a text position ("1:43", notation) stays as it is.
    if (!path.empty() && path.front() != '/') return std::string(path);
    return std::string(prefix) + std::string(path);
}
void prefixError(Error& error, std::string_view prefix) {
    error.path = pointerPrefix(prefix, error.path);
    for (auto& detail : error.details) prefixError(detail, prefix);
}

// What the caller sees when the arguments do not fit: every finding in `details`, and the first
// one's correction in the hint too, for clients that show only the outer hint.
Error argumentsRefused(const std::string& name, Error found) {
    Error error("command.invalid_args", "invalid arguments for " + name, "/args",
                "fix the listed argument errors");
    if (found.details.empty())
        error.details.push_back(std::move(found));
    else
        error.details = std::move(found.details);
    for (auto& detail : error.details) prefixError(detail, "/args");
    const auto& first = error.details.front();
    if (!first.hint.empty() && first.path.size() + first.hint.size() <= 300)
        error.hint = first.path + " — " + first.hint;
    return error;
}

using SavedResults = std::map<std::string, json::Value>;

// The member or item of `value` that `key` names, or null.
const json::Value* memberOrItem(const json::Value& value, std::string_view key) {
    if (value.isObject()) return value.find(key);
    if (!value.isArray()) return nullptr;
    std::size_t index = 0;
    const auto* end = key.data() + key.size();
    const auto [at, error] = std::from_chars(key.data(), end, index);
    return error == std::errc{} && at == end && index < value.size() ? &value.at(index) : nullptr;
}

// What `name.member.0` names in the results of earlier steps.
Result<json::Value> savedValue(std::string_view expression, const SavedResults& saved,
                               const std::string& path) {
    const auto dot = expression.find('.');
    const auto it = saved.find(std::string(expression.substr(0, dot)));
    const json::Value* current = it == saved.end() ? nullptr : &it->second;
    for (auto at = dot; current && at != std::string_view::npos;) {
        const auto next = expression.find('.', at + 1);
        current = memberOrItem(*current, expression.substr(at + 1, next - at - 1));
        at = next;
    }
    if (current) return *current;
    std::string names;
    for (const auto& [name, unused] : saved) names += (names.empty() ? "" : ", ") + name;
    return Error("batch.bad_reference",
                 "unknown step reference \"" + std::string(expression) + "\"", path,
                 "available names: " + (names.empty() ? "(none)" : names));
}

// `value` with each "${name.member}" string replaced by what it names.
Result<json::Value> resolveReferences(const json::Value& value, const SavedResults& saved,
                                      const std::string& path) {
    if (value.isString()) {
        const std::string_view text = value.asString();
        if (text.size() < 4 || !text.starts_with("${") || !text.ends_with('}')) return value;
        return savedValue(text.substr(2, text.size() - 3), saved, path);
    }
    if (value.isArray()) {
        json::Value out = json::Value::array();
        for (std::size_t i = 0; i < value.size(); ++i) {
            auto child =
                resolveReferences(value.at(i), saved, json::pointerJoin(path, std::to_string(i)));
            if (!child) return child;
            out.push_back(std::move(*child));
        }
        return out;
    }
    if (value.isObject()) {
        json::Value out = json::Value::object();
        for (const auto& member : value.asObject()) {
            auto child =
                resolveReferences(member.value, saved, json::pointerJoin(path, member.key));
            if (!child) return child;
            out[member.key] = std::move(*child);
        }
        return out;
    }
    return value;
}
}  // namespace

std::uint64_t Host::clockMs() const {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
}

Dispatcher::~Dispatcher() {
    host_.stopJobs();
    host_.dispatcherAttached(nullptr);
}

Result<json::Value> Dispatcher::guarded(Admission admission,
                                        const std::function<Result<json::Value>()>& body) {
    admissions_.push_back(std::move(admission));
    struct Pop {
        std::vector<Admission>& entries;
        ~Pop() { entries.pop_back(); }
    } pop{admissions_};
    return body();
}

Dispatcher::Dispatcher(const Registry& registry, Host& host) : registry_(registry), host_(host) {
    jobs_.setWaker([this] { host_.workQueued(); });
    host_.dispatcherAttached(this);
}

Result<json::Value> Dispatcher::execute(const Invocation& invocation) {
    auto result = dispatch(invocation);
    flushJobEvents();
    host_.commandFinished();
    return result;
}
void Dispatcher::post(std::string label, std::function<Status()> work, PostKind kind) {
    {
        std::lock_guard lock(postedMutex_);
        posted_.push_back({std::move(label), std::move(work), kind});
    }
    host_.workQueued();
}

void Dispatcher::flushJobEvents() {
    // Posted work first (it may execute commands, which flush again: the queue
    // is taken before running so nothing runs twice).
    for (;;) {
        std::vector<Posted> work;
        {
            std::lock_guard lock(postedMutex_);
            work.swap(posted_);
            if (transactionDepth_ > 0) {
                // Edits wait for the open transaction to close; they keep
                // their place ahead of anything posted later.
                auto edits = std::stable_partition(work.begin(), work.end(), [](const Posted& p) {
                    return p.kind != PostKind::Edit;
                });
                posted_.insert(posted_.begin(), std::make_move_iterator(edits),
                               std::make_move_iterator(work.end()));
                work.erase(edits, work.end());
            }
        }
        if (work.empty()) break;
        for (auto& [label, fn, kind] : work)
            if (auto done = fn(); !done) {
                auto payload =
                    json::Value::object({{"label", label}, {"error", done.error().toString()}});
                host_.emit("bus.post_failed", std::move(payload));
            }
    }
    for (auto& [topic, payload] : jobs_.drainEvents()) host_.emit(topic, std::move(payload));
}
Result<json::Value> Dispatcher::transact(std::string_view label, const Origin& origin,
                                         const std::function<Result<json::Value>()>& body) {
    if (transactionDepth_ > 0) return body();  // join the transaction already open
    auto transaction = host_.beginTransaction(origin, label);
    if (!transaction) return transaction.error();
    transactionFailure_.reset();
    ++transactionDepth_;
    auto result = body();
    --transactionDepth_;
    if (auto failure = std::exchange(transactionFailure_, {})) {
        Error error("transaction.restore_failed", "an invocation could not be restored", {},
                    "repair the reported host state before retrying the transaction");
        error.details.push_back(std::move(*failure));
        if (!result) error.details.push_back(result.error());
        result = std::move(error);
    }
    if (!result) {
        auto rollback = host_.rollbackTransaction(*transaction);
        if (!rollback) {
            auto error = rollback.error();
            error.details.push_back(result.error());
            return error;
        }
        return result;
    }
    auto committed = host_.commitTransaction(*transaction);
    if (!committed) {
        auto rollback = host_.rollbackTransaction(*transaction);
        if (!rollback) {
            auto error = rollback.error();
            error.details.push_back(committed.error());
            return error;
        }
        return committed.error();
    }
    return result;
}

Result<json::Value> Dispatcher::dispatch(const Invocation& invocation) {
    for (const auto& admit : admissions_)
        if (auto allowed = admit(invocation); !allowed) return allowed.error();
    if (transactionDepth_ > 0 && transactionFailure_) return *transactionFailure_;
    const auto start = std::chrono::steady_clock::now();
    LogRecord record;
    record.origin = invocation.origin;
    record.command = invocation.command;
    record.version = 0;
    record.args = invocation.args;
    auto result = run(invocation, record);
    record.seq = ++sequence_;
    record.time_ms = host_.clockMs();
    record.ok = result.ok();
    if (result)
        record.resultDigest = json::writeCompactPrefix(*result, 200);
    else
        record.errorCode = result.error().code;
    const auto took = std::chrono::steady_clock::now() - start;
    record.duration_us = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(took).count());
    host_.log(std::move(record));
    return result;
}

Result<json::Value> Dispatcher::run(const Invocation& invocation, LogRecord& record) {
    const auto named = detail::parseCommandName(invocation.command);
    if (!named) return named.error();
    record.command = named->name;
    record.version = named->version;
    const auto found = registry_.lookup(named->name, named->version);
    if (!found) return found.error();
    const CommandInfo& info = **found;
    record.version = info.version;
    // A registered command is noted for a crash report (its name and origin category, never its
    // arguments) and marked ended on every path out of here.
    const diagctx::CommandScope breadcrumb(info.name, breadcrumbOrigin(invocation.origin.type));
    const auto prepared = info.prepare(invocation.args);
    if (!prepared) return argumentsRefused(info.name, prepared.error());
    const bool joining = transactionDepth_ > 0;
    if (joining && info.kind == Kind::Action && !host_.actionTransactional(info.name))
        return Error("batch.not_transactional", "action cannot run inside a transaction",
                     "/command", "run it outside batch or make the host transaction-safe");
    if (info.name == "batch") {
        if (joining)
            return Error("batch.not_transactional", "nested batch is unsupported", "/command");
        return batch(invocation.args, invocation.origin);
    }
    Context context = host_.makeContext(invocation.origin);
    context.provide<const Registry>(registry_);
    context.provide<JobManager>(jobs_);
    context.provide<Dispatcher>(*this);
    const auto invoke = [&]() -> Result<json::Value> {
        std::function<Status()> restore;
        if (joining) {
            auto savepoint = host_.invocationSavepoint();
            if (!savepoint) return savepoint.error();
            restore = std::move(*savepoint);
        }
        auto result = handlerResult(info, *prepared, context);
        if (auto resolved = context.takeResolvedArgs()) record.args = std::move(*resolved);
        if (result) {
            if (info.kind != Kind::Query)
                host_.invoked(info.name, info.version, record.args, info.kind);
            return result;
        }
        if (!restore) return result;
        auto restored = restore();
        if (restored) return result;
        auto error = result.error();
        error.details.push_back(restored.error());
        if (!transactionFailure_) transactionFailure_ = restored.error();
        return error;
    };
    auto result = info.kind == Kind::Edit && !joining
                      ? transact(info.name, invocation.origin, invoke)
                      : invoke();
    if (result) detail::appendWarnings(*result, context.warnings());
    return result;
}

Result<json::Value> Dispatcher::handlerResult(const CommandInfo& info,
                                              const CommandInfo::Prepared& prepared,
                                              Context& context) {
    auto result = prepared(context);
    if (!result) {
        auto error = result.error();
        // A handler names the member at fault; the caller sent it under /args.
        if (error.path.starts_with('/') && !error.path.starts_with("/args"))
            prefixError(error, "/args");
        return error;
    }
    if (auto checked = info.validateResult(*result); !checked) {
        Error error("command.bad_result", "handler returned a value outside its result schema",
                    "/result", "fix the command handler or result schema");
        error.details.push_back(checked.error());
        return error;
    }
    return result;
}

Result<json::Value> Dispatcher::batch(const json::Value& args, const Origin& origin) {
    const auto batch = detail::batchArgsSchema().decode(args);
    if (!batch) return batch.error();
    const auto& steps = batch->steps;
    const auto stepPath = [](std::size_t i) {
        return json::pointerJoin("/steps", std::to_string(i));
    };
    // Every name and transaction rule is checked before any handler runs.
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const auto refused = [&](Error error) {
            prefixError(error, stepPath(i));
            return error;
        };
        const auto named = detail::parseCommandName(steps[i].command);
        if (!named) return refused(named.error());
        const auto info = registry_.lookup(named->name, named->version);
        if (!info) return refused(info.error());
        if ((*info)->name == "batch" ||
            ((*info)->kind == Kind::Action && !host_.actionTransactional((*info)->name)))
            return refused(Error("batch.not_transactional", "step cannot run inside a transaction",
                                 "", "remove this action or make it transaction-safe in the host"));
    }
    const std::string label = batch->label.value_or("");
    return transact(label, origin, [&]() -> Result<json::Value> {
        auto result = json::Value::object({{"label", label}, {"results", json::Value::array()}});
        SavedResults saved;
        for (std::size_t i = 0; i < steps.size(); ++i) {
            const auto path = stepPath(i);
            auto resolved = resolveReferences(steps[i].args.value_or(json::Value::object()), saved,
                                              path + "/args");
            if (!resolved) return resolved.error();
            auto output = dispatch({steps[i].command, std::move(*resolved), origin});
            if (!output) {
                auto detail = output.error();
                prefixError(detail, path);
                Error error("batch.step_failed", "batch step " + std::to_string(i) + " failed",
                            path, "fix this step and retry the batch");
                error.details.push_back(std::move(detail));
                return error;
            }
            if (steps[i].as) saved[*steps[i].as] = *output;
            result["results"].push_back(std::move(*output));
        }
        return result;
    });
}
}  // namespace supple::cmd
