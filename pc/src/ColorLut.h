#pragma once

#include <QImage>
#include <QString>
#include <QVector>

// A color LUT (input range 0-1), read from:
//  - .cube: 1D or 3D
//  - .ilut / .olut: DaVinci Resolve 1D input / output LUT, one line of integers per input
//    level (14 bits: 16384 lines / 12 bits: 4096 lines). Only files with the same curve in
//    every column are accepted: the meaning of each column is not documented.
// Used as is for the preview, and written with save() as a .cube for FFmpeg, so that both
// apply exactly the same values whatever the original file looks like.
class ColorLut {
public:
    bool load(const QString& file, QString* error);
    bool save(const QString& file) const;

    bool isNull() const { return m_size == 0; }
    bool is3D() const { return m_is3D; }
    int  size() const { return m_size; }

    // Applies the LUTs in order, rounding to 8 bits only once at the end (for the preview)
    static QImage apply(const QVector<ColorLut>& luts, const QImage& image);

private:
    struct Rgb { float r = 0, g = 0, b = 0; };

    bool loadResolve(const QString& file, int levels, QString* error);
    Rgb  map(const Rgb& in) const;

    QVector<Rgb> m_table;   // 3D: red varies fastest, then green, then blue
    int  m_size = 0;
    bool m_is3D = false;
};
