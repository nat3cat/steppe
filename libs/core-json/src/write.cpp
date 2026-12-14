// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/json/utf8.h>
#include <supple/json/write.h>
#include <algorithm>
#include <cassert>
#include <charconv>
#include <cmath>
#include <limits>
#include <optional>
#include <set>
namespace supple::json {
std::string formatDouble(double d) {
    if (d == 0) return "0.0";
    char buf[64];
    auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), d);
    if (ec != std::errc{}) return {};
    std::string out(buf, end);
    if (out.find_first_of(".eE") == std::string::npos) out += ".0";
    return out;
}
namespace {
// A string's bytes that do not form UTF-8 are written as U+FFFD, one per
// invalid byte, so whatever is written parses back.
// Report whether the encoded key contains U+FFFD, the only way two
// distinct object members can collide after UTF-8 repair.
constexpr auto unlimited = std::numeric_limits<std::size_t>::max();
bool quote(std::string& out, std::string_view s, std::size_t limit) {
    bool replacement = false;
    static constexpr char hex[] = "0123456789abcdef";
    out += '"';
    for (std::size_t i = 0; i < s.size() && out.size() < limit; ++i) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c >= 0x80) {
            if (const std::size_t n = utf8SequenceLength(s, i)) {
                if (c == 0xef && s.substr(i, n) == "\xEF\xBF\xBD") replacement = true;
                out.append(s.substr(i, n));
                i += n - 1;
            } else {
                replacement = true;
                out += "\xEF\xBF\xBD";
            }
            continue;
        }
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\t':
                out += "\\t";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
                break;
            default:
                if (c < 0x20) {
                    out += "\\u00";
                    out += hex[c >> 4];
                    out += hex[c & 15];
                } else
                    out += static_cast<char>(c);
        }
    }
    out += '"';
    return replacement;
}
class Writer {
  public:
    explicit Writer(const WriteOptions& o, bool permissive = false, std::size_t limit = unlimited)
        : opt_(o), permissive_(permissive), limit_(limit) {}
    Result<std::string> run(const Value& v) {
        if (!emit(v, 0)) return std::move(*error_);
        if (opt_.pretty) out_ += '\n';
        if (out_.size() > limit_) out_.resize(limit_);
        return std::move(out_);
    }

  private:
    const WriteOptions& opt_;
    const bool permissive_;
    const std::size_t limit_;
    std::optional<Error> error_;
    std::string out_;
    void spaces(int n) { out_.append(static_cast<std::size_t>(std::max(0, n)), ' '); }
    bool emit(const Value& v, int depth) {
        switch (v.type()) {
            case Type::Null:
                out_ += "null";
                return true;
            case Type::Bool:
                out_ += v.asBool() ? "true" : "false";
                return true;
            case Type::Int:
                out_ += std::to_string(v.asInt());
                return true;
            case Type::Double:
                if (!std::isfinite(v.asDouble())) {
                    if (!permissive_) {
                        error_ = Error("json.write.not_finite", "cannot write NaN or infinity", {},
                                       "use a finite number");
                        return false;
                    }
                    assert(false && "non-finite JSON number");
                    out_ += "null";
                    return true;
                }
                out_ += formatDouble(v.asDouble());
                return true;
            case Type::String:
                quote(out_, v.asString(), limit_);
                return true;
            case Type::Array: {
                const auto& a = v.asArray();
                out_ += '[';
                if (a.empty()) {
                    out_ += ']';
                    return true;
                }
                bool scalar = opt_.pretty && std::all_of(a.begin(), a.end(), [](const Value& x) {
                                  return !x.isArray() && !x.isObject();
                              });
                bool inlineArray = !opt_.pretty || scalar;
                if (opt_.pretty && scalar) {
                    WriteOptions compactOptions{false, false, opt_.indent, opt_.maxLineWidth};
                    Writer compact(compactOptions, permissive_);
                    auto trial = compact.run(v);
                    // The one-line pretty form is the compact form plus one space
                    // after each of the (size - 1) separating commas. The opening
                    // bracket is already in out_ and also counted in the trial.
                    const std::size_t lineStart =
                        out_.rfind('\n') == std::string::npos ? 0 : out_.rfind('\n') + 1;
                    const std::size_t column = out_.size() - lineStart - 1;
                    if (!trial || column + trial->size() + (a.size() - 1) >
                                      static_cast<std::size_t>(opt_.maxLineWidth))
                        inlineArray = false;
                }
                for (std::size_t i = 0; i < a.size() && out_.size() < limit_; ++i) {
                    if (i) out_ += ',';
                    if (opt_.pretty) {
                        if (inlineArray) {
                            if (i) out_ += ' ';
                        } else {
                            out_ += '\n';
                            spaces((depth + 1) * opt_.indent);
                        }
                    }
                    if (!emit(a[i], depth + 1)) return false;
                }
                if (opt_.pretty && !inlineArray) {
                    out_ += '\n';
                    spaces(depth * opt_.indent);
                }
                out_ += ']';
                return true;
            }
            case Type::Object: {
                out_ += '{';
                const auto& o = v.asObject();
                if (o.empty()) {
                    out_ += '}';
                    return true;
                }
                std::vector<const Member*> sorted;
                if (opt_.sortKeys) {
                    sorted.reserve(o.size());
                    for (const auto& member : o) sorted.push_back(&member);
                    std::sort(sorted.begin(), sorted.end(),
                              [](const Member* a, const Member* b) { return a->key < b->key; });
                }
                std::set<std::string> repaired;
                auto raw = o.begin();
                for (std::size_t i = 0; i < o.size() && out_.size() < limit_; ++i, ++raw) {
                    const auto& member = opt_.sortKeys ? *sorted[i] : *raw;
                    const auto before = out_.size();
                    if (i) out_ += ',';
                    if (opt_.pretty) {
                        out_ += '\n';
                        spaces((depth + 1) * opt_.indent);
                    }
                    // A repeated key can disappear entirely, including its comma.
                    // Look as far as the longest key already in this prefix.
                    const auto start = out_.size();
                    const auto keyLimit = start + std::min(limit_, unlimited - start);
                    if (quote(out_, member.key, keyLimit)) {
                        auto [key, inserted] = repaired.emplace(out_.substr(start));
                        if (!inserted) {
                            if (!permissive_) {
                                error_ = Error(
                                    "json.write.duplicate_key",
                                    "two keys both write as " + *key +
                                        " once their bytes that are not UTF-8 are replaced",
                                    {}, "make the keys UTF-8, or distinct in their UTF-8 parts");
                                return false;
                            }
                            out_.resize(before);
                            continue;
                        }
                    }
                    out_ += opt_.pretty ? ": " : ":";
                    if (out_.size() < limit_ && !emit(member.value, depth + 1)) return false;
                }
                if (opt_.pretty) {
                    out_ += '\n';
                    spaces(depth * opt_.indent);
                }
                out_ += '}';
                return true;
            }
        }
        return false;
    }
};
std::string writeAnyway(const Value& v, const WriteOptions& o, std::size_t limit = unlimited) {
    return Writer(o, true, limit).run(v).value();
}
}  // namespace
Result<std::string> write(const Value& v, const WriteOptions& o) { return Writer(o).run(v); }
std::string writeCompact(const Value& v) { return writeAnyway(v, {false}); }
std::string writeCompactPrefix(const Value& v, std::size_t bytes) {
    return writeAnyway(v, {false}, bytes);
}
std::string writeCanonical(const Value& v, int maxLineWidth) {
    return writeAnyway(v, {.maxLineWidth = maxLineWidth});
}
}  // namespace supple::json
