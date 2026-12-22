// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A history graph: columns of a ring, the newest at the right edge. Included
// in a script's namespace.

struct HistoryGraph {
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;
    double top = 0.0;  // the values at its top and its bottom
    double bottom = 0.0;
    double base = 0.0;  // the edge a filled history stands on
    int shown = 800;    // columns across it

    void place(double left, double upper, double width, double height, double topValue,
               double bottomValue, double baseline) {
        x = left;
        y = upper;
        w = width;
        h = height;
        top = topValue;
        bottom = bottomValue;
        base = baseline;
    }

    double at(double value) const {
        return y + h * clamp((top - value) / (top - bottom), 0.0, 1.0);
    }

    // Column j back from the newest, averaged with its neighbours.
    double eased(const SharedArray<float, 1024>& v, int head, int j, int count) const {
        const double here = v[wrap(head - 1 - j, 1024)];
        const double newer = j > 0 ? v[wrap(head - j, 1024)] : here;
        const double older = j + 1 < count ? v[wrap(head - 2 - j, 1024)] : here;
        return 0.25 * newer + 0.5 * here + 0.25 * older;
    }

    // Adds the newest `count` columns to the path, through the midpoints
    // between them; `filled` closes it along the base.
    void trace(Canvas& g, const SharedArray<float, 1024>& v, int head, int count,
               bool filled) const {
        const double step = w / (shown - 1.0);
        double px = x + w, py = at(eased(v, head, 0, count));
        if (filled) {
            g.moveTo(px, base);
            g.lineTo(px, py);
        } else {
            g.moveTo(px, py);
        }
        for (int j = 1; j < count; ++j) {
            const double nx = x + w - j * step;
            const double ny = at(eased(v, head, j, count));
            g.quadraticCurveTo(px, py, 0.5 * (px + nx), 0.5 * (py + ny));
            px = nx;
            py = ny;
        }
        g.lineTo(px, py);
        if (filled) {
            g.lineTo(px, base);
            g.closePath();
        }
    }
};
