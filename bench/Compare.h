// SPDX-License-Identifier: BSD-2-Clause-Patent
// Which lines of metal-bench differ between two drivers, from what several runs of each printed.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>
#include <string>
#include <vector>

class Comparison {
public:
    // With seven runs each, chance puts every run of one driver behind every run of the other once in 3,432 comparisons.
    static constexpr int Runs = 7;
    // Each driver is measured in a boot of its own, and two boots of one driver differ by some percent.
    static constexpr double Margin = 0.08;

    // What one run of a driver (0: before, 1: after) printed: NAME, tab, median, tab, unit. A name that comes again in a run, as "clock"
    // does, is another line.
    void add(int driver, const std::string &output) {
        std::map<std::string, int> seen;
        std::istringstream text(output);
        for (std::string row; std::getline(text, row);) {
            const size_t first = row.find('\t'), second = row.find('\t', first + 1);
            if (first == std::string::npos || second == std::string::npos) continue;
            std::string name = row.substr(0, first);
            if (const int count = ++seen[name]; count > 1) name += " " + std::to_string(count);
            const auto [place, added] = places.try_emplace(name, lines.size());
            if (added) lines.push_back({name, row.substr(second + 1), {}});
            lines[place->second].runs[driver].push_back(std::stod(row.substr(first + 1, second - first - 1)));
        }
    }

    // The runs of one driver, a blank line after each.
    void addRuns(int driver, std::istream &printed) {
        std::string run;
        for (std::string row; std::getline(printed, row);) {
            if (!row.empty()) run += row + "\n";
            else if (!run.empty()) add(driver, run), run.clear();
        }
        if (!run.empty()) add(driver, run);
    }

    struct Result {
        std::string text;
        int better = 0, worse = 0;
        bool complete = true;                              // every line came in every run
    };
    // A line differs when each run of one driver is beyond every run of the other, and the medians are further apart than Margin.
    Result result() {
        Result found;
        found.complete = !lines.empty();
        for (Line &line : lines) {
            for (auto &values : line.runs) {
                std::sort(values.begin(), values.end());
                if (values.size() != Runs) found.complete = false;
            }
            const auto &before = line.runs[0], &after = line.runs[1];
            if (before.size() != Runs || after.size() != Runs) {
                found.text += line.name + ": not in every run\n";
                continue;
            }
            const bool up = after.front() > before.back(), down = after.back() < before.front();
            const double old = before[Runs / 2], now = after[Runs / 2];
            if ((!up && !down) || std::abs(now - old) <= old * Margin) continue;
            const bool gain = up == (line.unit == "GB/s");  // every other unit is a time
            (gain ? found.better : found.worse)++;
            char row[320];
            snprintf(row, sizeof row, "%-58s %10.2f %10.2f %-4s %+7.1f%%  %s  (%.2f to %.2f, %.2f to %.2f)\n", line.name.c_str(), old, now,
                     line.unit.c_str(), (now / old - 1) * 100, gain ? "better" : "WORSE ", before.front(), before.back(), after.front(),
                     after.back());
            found.text += row;
        }
        found.text += std::to_string(lines.size()) + " lines, " + std::to_string(Runs) + " runs of each driver: " +
                      std::to_string(found.better) + " better, " + std::to_string(found.worse) + " worse\n";
        return found;
    }

private:
    struct Line {
        std::string name, unit;
        std::vector<double> runs[2];
    };
    std::vector<Line> lines;
    std::map<std::string, size_t> places;
};
