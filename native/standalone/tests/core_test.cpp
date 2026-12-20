// SPDX-License-Identifier: GPL-3.0-or-later
#include "../core.hpp"
#include <cassert>
#include <chrono>
#include <iostream>
#include <stdexcept>

using namespace kwriter;
static int advance(std::string_view s) { return s.size() == 1 ? 5 : 10; }
int main() {
    const auto stats=countWriting("〇𠀀，cafe\u0301 １２！\n😀");
    assert(stats.words==4 && stats.characters==9 && stats.withPunctuation==11);
    const auto blankStats=countWriting("、。！？　\t\n");
    assert(blankStats.words==0 && blankStats.characters==0 && blankStats.withPunctuation==4);
    NativeDocument d("A中😀B");
    d.setCaret(3); assert(d.caret() == 1);
    assert(d.moveRight() && d.caret() == 4);
    assert(d.moveRight() && d.caret() == 8);
    assert(d.backspace() && d.text() == "A中B" && d.caret() == 4);
    assert(d.undo() && d.text() == "A中😀B" && d.caret() == 8);
    assert(d.redo() && d.text() == "A中B");
    d.setCaret(1); assert(d.deleteForward() && d.text() == "AB");
    assert(d.undo() && d.text() == "A中B");
    assert(!d.insert(std::string("\xf0\x80\x80\x80",4)) && d.text() == "A中B");
    assert(!validUtf8(std::string("\xed\xa0\x80",3)));
    assert(!validUtf8(std::string("\xf4\x90\x80\x80",4)));
    assert(!validUtf8(std::string("\xc0\xaf",2)));
    assert(!validUtf8(std::string("\xe4\xb8",2)));
    try { d.setText(std::string("\xff",1)); assert(false); } catch (const std::invalid_argument&) {}
    assert(d.text() == "A中B");
    d.setCaret(d.text().size()); assert(d.newline() && d.insert("尾"));
    assert(d.undo() && d.text() == "A中B\n");
    assert(d.undo() && d.text() == "A中B");
    assert(d.redo() && d.text() == "A中B\n");
    assert(d.insert("新") && !d.redo());
    const ParagraphStyle prose{20,10,true,false};
    auto typeset=layoutText("甲乙丙丁戊己庚辛\n> 引用\n正文",70,advance,prose);
    assert(typeset.rows[0].indent==17&&typeset.rows[1].indent==0);
    assert(!typeset.rows[0].paragraphEnd&&typeset.rows[1].paragraphEnd);
    assert(typeset.rows[2].indent==0&&typeset.rows[3].indent==17);
    auto orphan=layoutText("甲乙丙丁戊己",50,advance,{0,10,true,false});
    assert(orphan.rows.size()==2&&orphan.rows.back().text=="己");
    auto readerOrphan=layoutText("甲乙丙丁戊己",50,advance,{0,10,true,true});
    assert(readerOrphan.rows.size()==2&&readerOrphan.rows.back().text=="戊己");
    const auto heading=layoutText("## 甲乙丙？丁",56,advance,prose);
    const auto extended=layoutText("## 甲乙丙？丁戊己",56,advance,prose);
    assert(heading.rows.front().text==extended.rows.front().text);
    assert(!heading.rows.front().indent);
    assert(layoutText("##标签",60,advance,prose).rows.front().indent>0);
    auto unit=layoutText("海拔12米以上",30,advance,{0,10,true,false});
    assert(unit.rows[0].text=="海拔"&&unit.rows[1].text.find("12米")==0);
    auto reader=layoutText("甲乙丙丁中ABC文字继续甲乙丙丁戊己庚辛壬癸甲乙丙丁戊己庚辛壬癸甲乙",340,advance,{20,10,true,true});
    assert(reader.rows.size()>1&&!reader.rows[0].gaps.empty()&&reader.rows[0].width<=260);
    auto empty = layoutText("", 20, advance); assert(empty.rows.size() == 1 && empty.rows[0].start == 0);
    auto hard = layoutText("\n中\n",20,advance);
    assert(hard.rows.size() == 3 && hard.rows[0].text.empty() && hard.rows[2].start == 5);
    assert(hard.caretRow(0) == 0 && hard.caretRow(1) == 1 && hard.caretRow(4) == 1 && hard.caretRow(5) == 2);
    auto l = layoutText("中文😀abc",20,advance);
    assert(l.rows.size() == 3 && l.rows[0].text == "中文" && l.rows[1].text == "😀" && l.rows[2].text == "abc");
    assert(l.caretRow(6) == 1 && l.caretX(6) == 0);
    NativeDocument vertical("中a\n中文\n中a"); vertical.setCaret(4);
    auto v = layoutText(vertical.text(),30,advance);
    assert(vertical.moveDown(v) && vertical.caret() == 8);
    assert(vertical.moveDown(v) && vertical.caret() == 16);
    assert(vertical.moveUp(v) && vertical.caret() == 8);
    auto punct = layoutText("中文，尾",20,advance);
    assert(punct.rows.size() == 3 && punct.rows[0].text == "中" && punct.rows[1].text == "文，");
    auto open = layoutText("中（文尾",20,advance);
    assert(open.rows[0].text == "中" && open.rows[1].text == "（文");
    auto over = layoutText("中😀",1,advance); assert(over.rows.size() == 2);
    auto before = layoutText("中中中中",20,advance), after = layoutText("中",20,advance);
    auto dirty = changedRowBand(before,after,16,0,100);
    assert(dirty.y == 0 && dirty.height == 32 && dirty.width == 100);
    auto unchanged = changedRowBand(before,before,16,0,100); assert(unchanged.empty());
    auto oldCaret = caretRect(before,0,16), newCaret = caretRect(before,6,16);
    auto both = unite(oldCaret,newCaret); assert(both.height == 32);
    auto clipped = clamp({-5,-5,20,20},{0,0,10,10}); assert(clipped.x == 0 && clipped.y == 0 && clipped.width == 10 && clipped.height == 10);
    std::string large;
    for (int i = 0; i < 10000; ++i) large += i % 2 ? "中" : "a";
    std::size_t measured = 0;
    auto start = std::chrono::steady_clock::now();
    auto workload = layoutText(large,600,[&](std::string_view s) { ++measured; return advance(s); });
    assert(measured == 10000 && !workload.rows.empty());
    NativeDocument many(large); many.setCaret(large.size());
    for (int i = 0; i < 100; ++i) assert(many.backspace());
    for (int i = 0; i < 100; ++i) assert(many.undo());
    assert(many.text() == large);
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count();
    std::cout << "core tests passed; 10000 scalars measured once each; workload " << elapsed << "ms\n";
}
