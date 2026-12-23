// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstdio>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "supple/script_runtime.h"

namespace supple::scriptc::test {

// What an editor hook does, as text: every Canvas call and Editor control in
// order, numbers to the last bit, so two paths can be compared.
class EditorRecorder final : public script::detail::Painter,
                             public script::detail::EditorBuilder,
                             public script::detail::EditorServices {
  public:
    explicit EditorRecorder(double w = 400, double h = 300) : width_(w), height_(h) {}

    std::vector<std::string> calls;

    // --- EditorServices ---
    char* text(int bytes) override {
        texts_.emplace_back(static_cast<size_t>(bytes), '\0');
        return texts_.back().data();
    }
    const char* paramText(int slot, double value) override {
        texts_.push_back(std::to_string(slot) + ":" + number(value));
        return texts_.back().c_str();
    }
    const char* paramName(int slot) override {
        texts_.push_back("param" + std::to_string(slot));
        return texts_.back().c_str();
    }
    double paramNormalized(int slot, double value) override { return slot + value / 1024.0; }
    void editParam(int slot, Edit kind, double value) override {
        add("edit", {double(slot), double(int(kind)), value});
    }
    void playNote(int key, double velocity, bool on) override {
        add("playNote", {double(key), velocity, double(on)});
    }

    // --- Painter ---
    double width() const override { return width_; }
    double height() const override { return height_; }
    void save() override { add("save"); }
    void restore() override { add("restore"); }
    void translate(double x, double y) override { add("translate", {x, y}); }
    void rotate(double a) override { add("rotate", {a}); }
    void scale(double x, double y) override { add("scale", {x, y}); }
    void fillStyle(int c) override { add("fillStyle", {double(c)}); }
    void strokeStyle(int c) override { add("strokeStyle", {double(c)}); }
    void globalAlpha(double a) override { add("globalAlpha", {a}); }
    void lineWidth(double w) override { add("lineWidth", {w}); }
    void lineCap(script::LineCap c) override { add("lineCap", {double(int(c))}); }
    void lineJoin(script::LineJoin j) override { add("lineJoin", {double(int(j))}); }
    void linearGradient(double a, double b, double c, double d, int e, int f) override {
        add("linearGradient", {a, b, c, d, double(e), double(f)});
    }
    void radialGradient(double a, double b, double c, double d, int e, int f) override {
        add("radialGradient", {a, b, c, d, double(e), double(f)});
    }
    void fillRect(double x, double y, double w, double h) override {
        add("fillRect", {x, y, w, h});
    }
    void strokeRect(double x, double y, double w, double h) override {
        add("strokeRect", {x, y, w, h});
    }
    void clearRect(double x, double y, double w, double h) override {
        add("clearRect", {x, y, w, h});
    }
    void beginPath() override { add("beginPath"); }
    void closePath() override { add("closePath"); }
    void moveTo(double x, double y) override { add("moveTo", {x, y}); }
    void lineTo(double x, double y) override { add("lineTo", {x, y}); }
    void bezierCurveTo(double a, double b, double c, double d, double x, double y) override {
        add("bezierCurveTo", {a, b, c, d, x, y});
    }
    void quadraticCurveTo(double a, double b, double x, double y) override {
        add("quadraticCurveTo", {a, b, x, y});
    }
    void arc(double x, double y, double r, double a, double b) override {
        add("arc", {x, y, r, a, b});
    }
    void arcTo(double a, double b, double c, double d, double r) override {
        add("arcTo", {a, b, c, d, r});
    }
    void rect(double x, double y, double w, double h) override { add("rect", {x, y, w, h}); }
    void roundRect(double x, double y, double w, double h, double r) override {
        add("roundRect", {x, y, w, h, r});
    }
    void ellipse(double x, double y, double a, double b) override { add("ellipse", {x, y, a, b}); }
    void circle(double x, double y, double r) override { add("circle", {x, y, r}); }
    void fill() override { add("fill"); }
    void stroke() override { add("stroke"); }
    void clip(double x, double y, double w, double h) override { add("clip", {x, y, w, h}); }
    void font(Face f, double size) override { add("font", {double(int(f)), size}); }
    void textAlign(script::TextAlign a) override { add("textAlign", {double(int(a))}); }
    void textBaseline(script::TextBaseline b) override { add("textBaseline", {double(int(b))}); }
    void fillText(const char* t, double x, double y) override {
        add(std::string("fillText ") + t, {x, y});
    }
    double measureText(const char* t) override { return 7.0 * static_cast<double>(std::strlen(t)); }
    void panel(double x, double y, double w, double h, const char* t) override {
        add(std::string("panel ") + t, {x, y, w, h});
    }
    void well(double x, double y, double w, double h) override { add("well", {x, y, w, h}); }
    void meter(double db, double x, double y, double w, double h) override {
        add("meter", {db, x, y, w, h});
    }
    void frequencyGrid(double x, double y, double w, double h, double a, double b) override {
        add("frequencyGrid", {x, y, w, h, a, b});
    }
    void levelGrid(double x, double y, double w, double h, double a, double b, double c) override {
        add("levelGrid", {x, y, w, h, a, b, c});
    }

    // --- EditorBuilder ---
    void keyInput() override { add("keyInput"); }
    void size(double w, double h) override { add("size", {w, h}); }
    void control(Control kind, int slot, double x, double y, double w, double h) override {
        add("control", {double(int(kind)), double(slot), x, y, w, h});
    }
    void xyPad(int a, int b, double x, double y, double w, double h) override {
        add("xyPad", {double(a), double(b), x, y, w, h});
    }
    void envelope(int a, int d, int s, int r, double x, double y, double w, double h) override {
        add("envelope", {double(a), double(d), double(s), double(r), x, y, w, h});
    }
    void file(const void*, double x, double y, double w, double h) override {
        add("file", {x, y, w, h});
    }
    void keyboard(int lo, int hi, double x, double y, double w, double h) override {
        add("keyboard", {double(lo), double(hi), x, y, w, h});
    }
    void meters(double x, double y, double w, double h) override { add("meters", {x, y, w, h}); }
    void routes(double x, double y, double w, double h) override { add("routes", {x, y, w, h}); }

  private:
    static std::string number(double v) {
        char b[40];
        std::snprintf(b, sizeof(b), "%.17g", v);
        return b;
    }
    void add(const std::string& name, std::initializer_list<double> args = {}) {
        std::string line = name;
        for (double a : args) line += " " + number(a);
        calls.push_back(std::move(line));
    }
    std::deque<std::string> texts_;
    double width_, height_;
};

}  // namespace supple::scriptc::test
