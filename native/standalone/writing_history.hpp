// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <ctime>
#include <map>
#include <string>

namespace kwriter {
struct WritingDay {
    std::uint64_t seconds=0, words=0, characters=0, withPunctuation=0;
};

// Offsets are in local calendar days (rather than multiples of 24 hours).
std::string writingDate(std::time_t now,int offset=0);

struct WritingMonth {
    int year,month;
    static WritingMonth local(std::time_t now);
    WritingMonth offset(int months) const;
    int days() const;
    int firstWeekday() const;
    std::string date(int day) const;
};

class WritingHistory {
public:
    explicit WritingHistory(std::string path);
    WritingDay at(const std::string& date) const;
    WritingDay total() const;
    void add(const std::string& date,WritingDay entry);
    bool save();
private:
    std::string path_;
    std::map<std::string,WritingDay> days_;
    std::uint64_t undatedSeconds_=0;
    bool dirty_=false;
};
}
