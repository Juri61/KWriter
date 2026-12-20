// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace kwriter {
using Measure = std::function<int(std::string_view)>; // One validated Unicode scalar.
bool validUtf8(std::string_view text);
std::size_t scalarSize(std::string_view text, std::size_t offset);
std::uint32_t scalarValue(std::string_view scalar); // One validated UTF-8 scalar.
struct WritingCounts { std::size_t words=0, characters=0, withPunctuation=0; };
WritingCounts countWriting(std::string_view text);
struct Stop { std::size_t byte; int x; };
struct Row {
    std::size_t start = 0, end = 0; // UTF-8 byte offsets; excludes a hard newline.
    std::string text;
    int width = 0, indent = 0;
    bool paragraphEnd = false;
    std::vector<std::pair<std::size_t,int>> gaps;
    std::vector<Stop> stops;
};
struct Layout {
    std::vector<Row> rows;
    std::size_t caretRow(std::size_t caret) const;
    int caretX(std::size_t caret) const;
    int caretX(std::size_t caret, const Measure&) const { return caretX(caret); }
    std::size_t nearestCaret(std::size_t row, int x) const;
};
struct ParagraphStyle {
    int indent = 0, em = 0;
    bool document = false, reader = false;
};
Layout layoutText(std::string_view text, int width, const Measure& measure, ParagraphStyle style = {});

class NativeDocument {
public:
    explicit NativeDocument(std::string text = {});
    const std::string& text() const { return text_; }
    std::size_t caret() const { return caret_; }
    void setText(std::string text); // Clears history; throws invalid_argument on invalid UTF-8.
    void setCaret(std::size_t byte); // Clamps backward to a scalar boundary.
    bool insert(std::string_view text); // Rejects invalid UTF-8 atomically.
    bool replaceRange(std::size_t start, std::size_t end, std::string_view text);
    bool newline() { return insert("\n"); }
    bool backspace();
    bool deleteForward();
    bool moveLeft();
    bool moveRight();
    bool moveUp(const Layout& layout);
    bool moveDown(const Layout& layout);
    bool undo();
    bool redo();
private:
    struct Edit { std::size_t pos, before, after; std::string removed, inserted; };
    bool replace(std::size_t pos, std::size_t count, std::string_view value);
    bool moveVertical(const Layout&, int delta);
    std::string text_;
    std::size_t caret_ = 0;
    int preferredX_ = -1;
    std::vector<Edit> undo_, redo_;
};

struct Rect { int x = 0, y = 0, width = 0, height = 0; bool empty() const { return width <= 0 || height <= 0; } };
Rect unite(Rect a, Rect b);
Rect clamp(Rect rectangle, Rect bounds);
// Text/reflow dirties the full changed row band. Caller adds old/new caret rectangles.
Rect changedRowBand(const Layout& oldLayout, const Layout& newLayout,
                    int rowHeight, int originY, int width);
Rect caretRect(const Layout&, std::size_t caret, int rowHeight,
               int originY = 0, int thickness = 2);
} // namespace kwriter
