#pragma once

#include <QImage>
#include <QImageReader>
#include <QSize>

// Drawings (SVG) are programs in a way: a small one can say to draw for hours, and nothing can stop a thread that does. They
// are drawn by another process of this program, which may take a few seconds and so much memory, and ends then.
namespace Drawing {
// Whether what the reader has is one.
bool is(const QImageReader &reader);
// Draws the file, as big as it says but within `most`; a null image when it cannot be drawn. `full` becomes its own size.
QImage read(const QString &path, const QSize &most, QSize *full = nullptr);
// What the other process does, asked for with `--draw WIDTH HEIGHT`: the file comes in, a line with the size and a PNG go out.
bool asked(int argc, char **argv);
int draw(int argc, char **argv);
}
