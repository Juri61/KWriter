// SPDX-License-Identifier: GPL-3.0-or-later
#include "core.hpp"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>

namespace kwriter {
namespace {
bool continuation(unsigned char c) { return (c & 0xc0) == 0x80; }
}
std::size_t scalarSize(std::string_view s, std::size_t p) {
    if (p >= s.size()) return 0;
    const auto c = static_cast<unsigned char>(s[p]);
    std::size_t n = c < 0x80 ? 1 : c >= 0xc2 && c <= 0xdf ? 2 : c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
    if (!n || p + n > s.size()) return 0;
    for (std::size_t k = 1; k < n; ++k) if (!continuation(static_cast<unsigned char>(s[p+k]))) return 0;
    if (n >= 3) {
        const auto second = static_cast<unsigned char>(s[p+1]);
        if ((c == 0xe0 && second < 0xa0) || (c == 0xed && second >= 0xa0) ||
            (c == 0xf0 && second < 0x90) || (c == 0xf4 && second >= 0x90)) return 0;
    }
    return n;
}
namespace {
std::size_t previous(std::string_view s, std::size_t p) {
    if (!p) return 0;
    --p;
    while (p && continuation(static_cast<unsigned char>(s[p]))) --p;
    return p;
}
bool contains(std::string_view set, std::string_view scalar) { return set.find(scalar) != std::string_view::npos; }
bool closing(std::string_view s) { return contains(",.!?:;)]}，。！？：；、）》」』】〕〉”’", s); }
bool opening(std::string_view s) { return contains("([{（《「『【〔〈“‘", s); }
bool latin(std::string_view s) {
    return s.size() == 1 && ((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= '0' && s[0] <= '9') || s[0] == '_');
}
}
bool validUtf8(std::string_view s) {
    for (std::size_t p = 0; p < s.size();) { auto n = scalarSize(s, p); if (!n) return false; p += n; }
    return true;
}
std::uint32_t scalarValue(std::string_view scalar) {
    auto first=static_cast<unsigned char>(scalar.front());
    if(scalar.size()==1)return first;
    std::uint32_t cp=first & (0x7fU >> scalar.size());
    for(std::size_t i=1;i<scalar.size();++i)cp=(cp<<6)|(static_cast<unsigned char>(scalar[i])&0x3fU);
    return cp;
}
namespace {
enum class Category { Other, Word, Punctuation, Symbol, Mark };
struct CategoryRange { std::uint32_t first, last; Category category; };
constexpr CategoryRange categories[] = {
#include "unicode_count_ranges.inc"
};
Category categoryOf(std::uint32_t cp) {
    auto it=std::lower_bound(std::begin(categories),std::end(categories),cp,
        [](const CategoryRange& range,std::uint32_t value){return range.last<value;});
    return it!=std::end(categories)&&it->first<=cp?it->category:Category::Other;
}
bool han(std::uint32_t cp) {
    return cp==0x3007||(cp>=0x3400&&cp<=0x4dbf)||(cp>=0x4e00&&cp<=0x9fff)||
           (cp>=0xf900&&cp<=0xfaff)||(cp>=0x20000&&cp<=0x3347f);
}
}
WritingCounts countWriting(std::string_view text) {
    WritingCounts result;
    bool inWord=false;
    for(std::size_t at=0;at<text.size();){
        auto size=scalarSize(text,at);
        if(!size){++at;inWord=false;continue;}
        auto cp=scalarValue(text.substr(at,size));
        at+=size;
        auto category=categoryOf(cp);
        if(category==Category::Mark)continue;
        const bool word=category==Category::Word;
        const bool ideograph=word&&han(cp);
        if(word||category==Category::Symbol)++result.characters;
        if(word||category==Category::Symbol||category==Category::Punctuation)++result.withPunctuation;
        if(word&&(!inWord||ideograph))++result.words;
        inWord=word&&!ideograph;
    }
    return result;
}
NativeDocument::NativeDocument(std::string s) { setText(std::move(s)); }
void NativeDocument::setText(std::string s) {
    if (!validUtf8(s)) throw std::invalid_argument("Document is not valid UTF-8");
    text_ = std::move(s);
    caret_ = 0; preferredX_ = -1; undo_.clear(); redo_.clear();
}
void NativeDocument::setCaret(std::size_t p) {
    p = std::min(p, text_.size());
    while (p < text_.size() && p && continuation(static_cast<unsigned char>(text_[p]))) --p;
    caret_ = p; preferredX_ = -1;
}
bool NativeDocument::replace(std::size_t p, std::size_t count, std::string_view value) {
    if (!count && value.empty()) return false;
    Edit e{p, caret_, p + value.size(), text_.substr(p, count), std::string(value)};
    text_.replace(p, count, e.inserted); caret_ = e.after;
    undo_.push_back(std::move(e)); redo_.clear(); preferredX_ = -1;
    size_t bytes=0,keep=0;
    for(auto it=undo_.rbegin();it!=undo_.rend()&&keep<2048;++it){
        bytes+=it->removed.size()+it->inserted.size();
        if(keep&&bytes>4*1024*1024)break;
        ++keep;
    }
    if(keep<undo_.size())undo_.erase(undo_.begin(),undo_.end()-keep);
    return true;
}
bool NativeDocument::replaceRange(std::size_t start, std::size_t end, std::string_view value) {
    if(start>end||end>text_.size()||value.find(char(0))!=std::string_view::npos||!validUtf8(value))return false;
    auto boundary=[&](std::size_t i){return i==text_.size()||!continuation(static_cast<unsigned char>(text_[i]));};
    if(!boundary(start)||!boundary(end)||text_.size()-(end-start)+value.size()>1024*1024)return false;
    return replace(start,end-start,value);
}
bool NativeDocument::insert(std::string_view s) { return replaceRange(caret_,caret_,s); }
bool NativeDocument::backspace() { auto p = previous(text_, caret_); return caret_ && replace(p, caret_ - p, {}); }
bool NativeDocument::deleteForward() { return caret_ < text_.size() && replace(caret_, scalarSize(text_, caret_), {}); }
bool NativeDocument::moveLeft() { auto p = previous(text_, caret_); bool moved = p != caret_; setCaret(p); return moved; }
bool NativeDocument::moveRight() { auto p = caret_ + scalarSize(text_, caret_); bool moved = p != caret_; setCaret(p); return moved; }
bool NativeDocument::moveVertical(const Layout& l, int delta) {
    if (l.rows.empty()) return false;
    auto row = l.caretRow(caret_);
    if ((delta < 0 && row == 0) || (delta > 0 && row + 1 >= l.rows.size())) return false;
    if (preferredX_ < 0) preferredX_ = l.caretX(caret_);
    auto target = l.nearestCaret(delta < 0 ? row - 1 : row + 1, preferredX_);
    bool moved = target != caret_; caret_ = target; return moved;
}
bool NativeDocument::moveUp(const Layout& l) { return moveVertical(l, -1); }
bool NativeDocument::moveDown(const Layout& l) { return moveVertical(l, 1); }
bool NativeDocument::undo() {
    if (undo_.empty()) return false;
    Edit e = std::move(undo_.back()); undo_.pop_back();
    text_.replace(e.pos, e.inserted.size(), e.removed); caret_ = e.before;
    redo_.push_back(std::move(e)); preferredX_ = -1; return true;
}
bool NativeDocument::redo() {
    if (redo_.empty()) return false;
    Edit e = std::move(redo_.back()); redo_.pop_back();
    text_.replace(e.pos, e.removed.size(), e.inserted); caret_ = e.after;
    undo_.push_back(std::move(e)); preferredX_ = -1; return true;
}

Layout layoutText(std::string_view text, int width, const Measure& measure, ParagraphStyle style) {
    Layout layout;
    if (!validUtf8(text)) return layout;
    width=std::max(1,width);
    struct Glyph { std::size_t pos,size; int width; std::uint32_t cp; };
    std::vector<Glyph> glyphs;
    for(std::size_t p=0;p<text.size();){
        auto n=scalarSize(text,p);
        auto value=text.substr(p,n);
        glyphs.push_back({p,n,value=="\n"?0:std::max(0,measure(value)),scalarValue(value)});
        p+=n;
    }
    const auto count=glyphs.size();
    auto scalar=[&](std::size_t i){return text.substr(glyphs[i].pos,glyphs[i].size);};
    auto digit=[&](std::size_t i){auto cp=glyphs[i].cp;return (cp>='0'&&cp<='9')||(cp>=0xff10&&cp<=0xff19);};
    auto legal=[&](std::size_t i){
        const auto a=scalar(i-1),b=scalar(i);
        if(closing(b)||opening(a)||(latin(a)&&latin(b)))return false;
        if(!style.document)return true;
        if(categoryOf(glyphs[i].cp)==Category::Mark||a=="—")return false;
        if(digit(i-1)){
            static constexpr std::string_view units[]={"%", "％", "℃", "°", "年","月","日","元","万","亿","米","秒","分","时","斤","吨","页","岁","个","倍","字","度","千","毫","厘","公"};
            for(auto unit:units)if(b==unit)return false;
            if((b=="."||b==",")&&i+1<count&&digit(i+1))return false;
        }
        if((a=="."||a==",")&&i>=2&&digit(i-2)&&digit(i))return false;
        return true;
    };
    bool fenced=false;
    char fence=0;
    size_t fenceLength=0;
    for(size_t paragraph=0;paragraph<=count;){
        size_t end=paragraph;
        while(end<count&&scalar(end)!="\n")++end;
        bool prose=style.document&&paragraph<end&&!fenced;
        bool heading=false;
        if(style.document&&paragraph<end){
            const auto at=glyphs[paragraph].pos;
            const auto stop=end<count?glyphs[end].pos:text.size();
            auto line=text.substr(at,stop-at);
            const auto initial=line.front();
            const auto lead=line.find_first_not_of(' ');
            const char marker=lead<4&&lead<line.size()?line[lead]:0;
            if(marker=='#'){
                const auto hashes=line.find_first_not_of('#',lead);
                heading=hashes!=line.npos&&hashes-lead<=6&&(line[hashes]==' '||line[hashes]=='\t');
            }
            if(initial==' '||initial=='\t'||line.substr(0,3)=="　"||heading||initial=='>'||initial=='|'||
               line.substr(0,2)=="- "||line.substr(0,2)=="* "||line.substr(0,2)=="+ "||
               line.substr(0,3)=="---"||line.substr(0,3)=="***"||line.substr(0,3)=="___")prose=false;
            if(initial>='0'&&initial<='9'){
                auto after=line.find_first_not_of("0123456789");
                if(after!=std::string_view::npos&&(line.substr(after,2)==". "||line.substr(after,2)==") "))prose=false;
            }
            if(marker=='`'||marker=='~'){
                auto last=std::min(line.find_first_not_of(marker,lead),line.size());
                if(last-lead>=3){
                    if(!fenced&&line.find(line.substr(lead,last-lead),last)==line.npos){
                        fenced=true;fence=marker;fenceLength=last-lead;prose=false;
                    }else if(fenced&&marker==fence&&last-lead>=fenceLength&&line.substr(last).find_first_not_of(" \t\r")==std::string_view::npos)fenced=false;
                }
            }
        }
        size_t hanCount=0, latinCount=0;
        if(style.document&&prose){
            for(size_t i=paragraph;i<end;++i){
                hanCount+=han(glyphs[i].cp);
                latinCount+=latin(scalar(i));
            }
        }
        const bool reader=style.reader&&hanCount>=30&&hanCount>latinCount&&style.em>0&&width/style.em>=15;
        const int column=reader?std::min(26,width/style.em)*style.em:width;
        const bool emptyEditorRow=style.document&&!style.reader&&!fenced&&paragraph==end;
        const int indent=(emptyEditorRow||(prose&&(!style.reader||hanCount>latinCount)))?std::clamp(style.indent,0,column/4):0;
        auto gap=[&](size_t i){
            if(!reader)return 0;
            return ((han(glyphs[i-1].cp)&&latin(scalar(i)))||(latin(scalar(i-1))&&han(glyphs[i].cp)))?std::max(1,style.em/8):0;
        };
        auto advance=[&](size_t first,size_t last,int inset){
            int used=inset;
            for(size_t i=first;i<last;++i)used+=glyphs[i].width+(i==first?0:gap(i));
            return used;
        };
        auto wrap=[&](int limit){
            std::vector<std::pair<size_t,size_t>> ranges;
            size_t first=paragraph;
            do{
                size_t next=first,lastLegal=first;
                int used=first==paragraph?indent:0;
                while(next<end){
                    int add=glyphs[next].width+(next==first?0:gap(next));
                    if(next>first&&used+add>limit)break;
                    used+=add;
                    ++next;
                    if(next<end&&legal(next))lastLegal=next;
                }
                if(next<end&&lastLegal>first)next=lastLegal;
                ranges.emplace_back(first,next);
                first=next;
            }while(first<end);
            return ranges;
        };
        auto ranges=wrap(column);
        if(style.reader&&heading&&ranges.size()>=2&&ranges.size()<=6){
            const size_t target=ranges.size();
            int lower=std::max(1,column*2/3),upper=column;
            while(lower<upper){
                const int mid=(lower+upper)/2;
                if(wrap(mid).size()>target)lower=mid+1;else upper=mid;
            }
            auto balanced=wrap(lower);
            if(balanced.size()==target)ranges=std::move(balanced);
        }
        if(style.reader&&ranges.size()>1){
            auto& prev=ranges[ranges.size()-2];auto& last=ranges.back();
            int meaningful=0;
            for(size_t j=last.first;j<last.second;++j)meaningful+=han(glyphs[j].cp)||latin(scalar(j));
            if(meaningful==1)
                for(size_t j=prev.second-1;j>prev.first;--j){
                    if(legal(j)&&advance(j,last.second,0)<=column){
                        int extra=0;
                        for(size_t k=j;k<last.first;++k)extra+=han(glyphs[k].cp)||latin(scalar(k));
                        if(extra){prev.second=last.first=j;break;}
                    }
                }
        }
        for(size_t n=0;n<ranges.size();++n){
            const auto [first,last]=ranges[n];
            Row row;
            row.start=first<count?glyphs[first].pos:text.size();
            row.end=last>first?glyphs[last-1].pos+glyphs[last-1].size:row.start;
            row.text=text.substr(row.start,row.end-row.start);
            row.indent=n==0?indent:0;
            row.paragraphEnd=n+1==ranges.size();
            row.width=row.indent;
            row.stops.push_back({row.start,row.indent});
            const int slack=column-advance(first,last,row.indent);
            int slots=0;
            if(reader&&!row.paragraphEnd&&slack>0)
                for(size_t j=first+1;j<last;++j)slots+=han(glyphs[j-1].cp)&&han(glyphs[j].cp)&&legal(j);
            if(slots&&slack>slots*(style.em/6))slots=0;
            int distributed=0;
            for(size_t j=first;j<last;++j){
                int space=j>first?gap(j):0;
                if(slots&&j>first&&han(glyphs[j-1].cp)&&han(glyphs[j].cp)&&legal(j)){
                    ++distributed;
                    space+=distributed*slack/slots-(distributed-1)*slack/slots;
                }
                if(space)row.gaps.emplace_back(glyphs[j].pos-row.start,space);
                row.width+=space+glyphs[j].width;
                row.stops.push_back({glyphs[j].pos+glyphs[j].size,row.width});
            }
            layout.rows.push_back(std::move(row));
        }
        if(end==count)break;
        paragraph=end+1;
    }
    return layout;
}
std::size_t Layout::caretRow(std::size_t caret) const {
    if (rows.empty()) return 0;
    auto it = std::upper_bound(rows.begin(), rows.end(), caret, [](std::size_t p, const Row& r) { return p < r.start; });
    return it == rows.begin() ? 0 : static_cast<std::size_t>(it - rows.begin() - 1);
}
int Layout::caretX(std::size_t caret) const {
    if (rows.empty()) return 0;
    auto& row = rows[caretRow(caret)];
    auto it = std::upper_bound(row.stops.begin(), row.stops.end(), caret, [](std::size_t p, const Stop& s) { return p < s.byte; });
    return it == row.stops.begin() ? 0 : (it - 1)->x;
}
std::size_t Layout::nearestCaret(std::size_t row, int x) const {
    if (rows.empty()) return 0;
    row = std::min(row, rows.size()-1);
    auto& r = rows[row];
    // A soft-wrap end belongs to the next row, so upward movement stops at its last visible scalar.
    auto count = r.stops.size();
    if (row+1 < rows.size() && rows[row+1].start == r.end && count > 1) --count;
    std::size_t best = 0; long long distance = std::numeric_limits<long long>::max();
    for (std::size_t i = 0; i < count; ++i) {
        auto d = std::abs(static_cast<long long>(r.stops[i].x) - x);
        if (d < distance) { distance = d; best = i; }
    }
    return r.stops[best].byte;
}
Rect unite(Rect a, Rect b) {
    if (a.empty()) return b; if (b.empty()) return a;
    int x = std::min(a.x,b.x), y = std::min(a.y,b.y);
    return {x,y,std::max(a.x+a.width,b.x+b.width)-x,std::max(a.y+a.height,b.y+b.height)-y};
}
Rect clamp(Rect r, Rect bounds) {
    int x = std::max(r.x,bounds.x), y = std::max(r.y,bounds.y);
    return {x,y,std::max(0,std::min(r.x+r.width,bounds.x+bounds.width)-x),std::max(0,std::min(r.y+r.height,bounds.y+bounds.height)-y)};
}
Rect changedRowBand(const Layout& a, const Layout& b, int height, int y, int width) {
    std::size_t common = std::min(a.rows.size(), b.rows.size()), first = 0;
    while (first < common && a.rows[first].text == b.rows[first].text && a.rows[first].width == b.rows[first].width) ++first;
    auto end = std::max(a.rows.size(), b.rows.size());
    if (first == end) return {};
    // Include all downstream rows, including disappeared rows, to erase stale ink after reflow.
    return {0,y + static_cast<int>(first)*height,width,static_cast<int>(end-first)*height};
}
Rect caretRect(const Layout& l, std::size_t caret, int height, int y, int thickness) {
    return {l.caretX(caret), y + static_cast<int>(l.caretRow(caret))*height, thickness, height};
}
} // namespace kwriter
