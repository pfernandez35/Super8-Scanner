#include "ColorLut.h"

#include <QCoreApplication>
#include <QFile>

#include <cmath>

namespace {
QString tr(const char* text) { return QCoreApplication::translate("ColorLut", text); }

int toByte(float v) { return int(qBound(0.0f, v, 1.0f) * 255.0f + 0.5f); }
}

bool ColorLut::load(const QString& fileName, QString* error) {
    if (fileName.endsWith(".ilut", Qt::CaseInsensitive)) return loadResolve(fileName, 16384, error);
    if (fileName.endsWith(".olut", Qt::CaseInsensitive)) return loadResolve(fileName, 4096, error);

    *this = ColorLut();
    auto fail = [&](const QString& reason) {
        *this = ColorLut();
        *error = reason;
        return false;
    };

    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly)) return fail(tr("cannot read the file (%1)").arg(file.errorString()));

    qsizetype expected = 0;
    while (!file.atEnd()) {
        const QByteArray line = file.readLine(4096).simplified();
        if (line.isEmpty() || line.startsWith('#')) continue;
        const QList<QByteArray> words = line.split(' ');
        const QByteArray& key = words[0];

        if (key == "LUT_3D_SIZE" || key == "LUT_1D_SIZE") {
            if (m_size) return fail(tr("files combining several LUTs are not supported"));
            m_is3D = key == "LUT_3D_SIZE";
            const int size = words.value(1).toInt();
            if (size < 2 || size > (m_is3D ? 129 : 65536)) return fail(tr("unsupported LUT size"));
            m_size = size;
            expected = m_is3D ? qsizetype(size) * size * size : size;
            m_table.reserve(expected);
        } else if (key == "DOMAIN_MIN" || key == "DOMAIN_MAX"
                   || key == "LUT_1D_INPUT_RANGE" || key == "LUT_3D_INPUT_RANGE") {
            // Only the standard 0-1 input range
            const bool range = key.endsWith("_RANGE");
            bool standard = words.size() == (range ? 3 : 4);
            for (int i = 1; i < words.size(); ++i) {
                bool ok = false;
                const float wanted = range ? float(i - 1) : (key == "DOMAIN_MAX" ? 1.0f : 0.0f);
                standard = std::abs(words[i].toFloat(&ok) - wanted) < 1e-4f && ok && standard;
            }
            if (!standard) return fail(tr("only LUTs with a 0-1 input range are supported"));
        } else {
            bool isNumber = false;
            key.toFloat(&isNumber);
            if (!isNumber) continue;   // TITLE and other keywords
            bool okR = false, okG = false, okB = false;
            const Rgb c { words[0].toFloat(&okR), words.value(1).toFloat(&okG), words.value(2).toFloat(&okB) };
            if (words.size() != 3 || !okR || !okG || !okB
                || !std::isfinite(c.r) || !std::isfinite(c.g) || !std::isfinite(c.b))
                return fail(tr("invalid color value"));
            if (!m_size || m_table.size() >= expected) return fail(tr("unexpected number of values"));
            m_table.append(c);
        }
    }
    if (!m_size) return fail(tr("not a .cube LUT"));
    if (m_table.size() != expected) return fail(tr("unexpected number of values"));
    return true;
}

bool ColorLut::loadResolve(const QString& fileName, int levels, QString* error) {
    *this = ColorLut();
    auto fail = [&](const QString& reason) {
        *this = ColorLut();
        *error = reason;
        return false;
    };

    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly)) return fail(tr("cannot read the file (%1)").arg(file.errorString()));

    const float max = levels - 1;
    m_table.reserve(levels);
    while (!file.atEnd()) {
        const QByteArray line = file.readLine(4096).trimmed();
        // Header written by Resolve. Its LUT_1D_SIZE counts every column, not the levels:
        // the number of lines is checked instead
        if (line.isEmpty() || line.startsWith('#') || line.startsWith("TITLE") || line.startsWith("LUT_1D_"))
            continue;
        const QList<QByteArray> words = line.split(',');
        if (words.size() < 3) return fail(tr("invalid line"));
        float value = 0;
        for (int i = 0; i < words.size(); ++i) {
            bool ok = false;
            const float v = words[i].trimmed().toFloat(&ok);
            if (!ok || !(v >= 0 && v <= max)) return fail(tr("invalid color value"));
            if (i > 0 && v != value) return fail(tr("only files with the same curve in every column are supported"));
            value = v;
        }
        if (m_table.size() >= levels) return fail(tr("unexpected number of values"));
        m_table.append({ value / max, value / max, value / max });
    }
    if (m_table.size() != levels) return fail(tr("unexpected number of values"));
    m_size = levels;
    return true;
}

bool ColorLut::save(const QString& fileName) const {
    QFile file(fileName);
    if (isNull() || !file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    QByteArray text = (m_is3D ? "LUT_3D_SIZE " : "LUT_1D_SIZE ") + QByteArray::number(m_size) + '\n';
    for (const Rgb& c : m_table) {
        text += QByteArray::number(c.r, 'f', 7) + ' ' + QByteArray::number(c.g, 'f', 7) + ' '
              + QByteArray::number(c.b, 'f', 7) + '\n';
    }
    return file.write(text) == text.size() && file.flush();
}

// Linear (1D) or tetrahedral (3D) interpolation, like FFmpeg's lut1d and lut3d
inline ColorLut::Rgb ColorLut::map(const Rgb& in) const {
    const int last = m_size - 1;
    const float r = qBound(0.0f, in.r, 1.0f) * last;
    const float g = qBound(0.0f, in.g, 1.0f) * last;
    const float b = qBound(0.0f, in.b, 1.0f) * last;
    // Index of the point below, and the fraction above it
    const int ir = qMin(int(r), last - 1), ig = qMin(int(g), last - 1), ib = qMin(int(b), last - 1);
    float f1 = r - ir, f2 = g - ig, f3 = b - ib;
    const Rgb* table = m_table.constData();

    if (!m_is3D) {
        return { table[ir].r + (table[ir + 1].r - table[ir].r) * f1,
                 table[ig].g + (table[ig + 1].g - table[ig].g) * f2,
                 table[ib].b + (table[ib + 1].b - table[ib].b) * f3 };
    }

    // Go from the lower corner of the cell to the upper one, along the axes in decreasing
    // order of their fraction
    int s1 = 1, s2 = m_size, s3 = m_size * m_size;
    const Rgb* p = table + ir + ig * s2 + ib * s3;
    if (f1 < f2) { std::swap(f1, f2); std::swap(s1, s2); }
    if (f2 < f3) { std::swap(f2, f3); std::swap(s2, s3); }
    if (f1 < f2) { std::swap(f1, f2); std::swap(s1, s2); }
    const Rgb& c0 = p[0];
    const Rgb& c1 = p[s1];
    const Rgb& c2 = p[s1 + s2];
    const Rgb& c3 = p[s1 + s2 + s3];
    const float w0 = 1 - f1, w1 = f1 - f2, w2 = f2 - f3, w3 = f3;
    return { w0 * c0.r + w1 * c1.r + w2 * c2.r + w3 * c3.r,
             w0 * c0.g + w1 * c1.g + w2 * c2.g + w3 * c3.g,
             w0 * c0.b + w1 * c1.b + w2 * c2.b + w3 * c3.b };
}

QImage ColorLut::apply(const QVector<ColorLut>& luts, const QImage& source) {
    if (luts.isEmpty() || source.isNull()) return source;
    QImage image = source.convertToFormat(QImage::Format_RGB32);
    for (int y = 0; y < image.height(); ++y) {
        auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            Rgb c { qRed(line[x]) / 255.0f, qGreen(line[x]) / 255.0f, qBlue(line[x]) / 255.0f };
            for (const ColorLut& lut : luts) c = lut.map(c);
            line[x] = qRgb(toByte(c.r), toByte(c.g), toByte(c.b));
        }
    }
    return image;
}
