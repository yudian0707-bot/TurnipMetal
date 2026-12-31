// SPDX-License-Identifier: BSD-2-Clause-Patent
// A set whose changes take effect together: commit goes through what changed since the last one, however much the set holds. The set owns
// what it was given until its removal is committed. tests/residency.cpp has numbers for members, a residency set allocations.
#pragma once
#include <functional>
#include <unordered_set>
#include <utility>

template <typename Member, typename Hash = std::hash<Member>> class StagedSet {
public:
    using Members = std::unordered_set<Member, Hash>;

    // With the changes that are not committed yet.
    const Members &wanted() const { return _wanted; }

    void add(const Member &member) {
        if (_wanted.insert(member).second && !_removed.erase(member)) _added.insert(member);
    }
    void remove(const Member &member) {
        if (_wanted.erase(member) && !_added.erase(member)) _removed.insert(member);
    }
    void removeAll() {
        for (const Member &member : _wanted)
            if (!_added.contains(member)) _removed.insert(member);
        _wanted.clear();
        _added.clear();
    }

    // Calls ADDED and REMOVED for what the last commit did not have, and for what it alone had.
    template <typename Added, typename Removed> void commit(Added added, Removed removed) {
        for (const Member &member : std::exchange(_added, {})) added(member);
        for (const Member &member : std::exchange(_removed, {})) removed(member);
    }
    // Calls VISIT for what the last commit left.
    template <typename Visit> void forEachCommitted(Visit visit) const {
        for (const Member &member : _wanted)
            if (!_added.contains(member)) visit(member);
        for (const Member &member : _removed) visit(member);
    }

private:
    Members _wanted, _added, _removed;      // the last two since the last commit, and with nothing in common
};
