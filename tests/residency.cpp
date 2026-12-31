// SPDX-License-Identifier: BSD-2-Clause-Patent
// The allocations of a residency set: changes show at once in what is wanted, and in what submissions see only after a commit, whose work
// is that of the changes.
#include "../driver/StagedSet.h"

#include <cstdio>
#include <memory>
#include <random>
#include <set>
#include <unistd.h>
#include <vector>

namespace {

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
            _exit(1); \
        } \
    } while (0)

using Numbers = std::set<int>;

struct Set {
    StagedSet<int> staged;
    Numbers seen;                                      // as commits reported it
    int visited = 0;

    void commit() {
        staged.commit([&](int member) { visited++; CHECK(seen.insert(member).second); },
                      [&](int member) { visited++; CHECK(seen.erase(member)); });
    }
    Numbers wanted() const { return {staged.wanted().begin(), staged.wanted().end()}; }
    Numbers committed() const {
        Numbers all;
        staged.forEachCommitted([&](int member) { CHECK(all.insert(member).second); });
        return all;
    }
};

void changesWaitForACommit() {
    Set set;
    set.staged.add(1), set.staged.add(2), set.staged.add(2);
    CHECK(set.wanted() == (Numbers{1, 2}) && set.committed().empty());
    set.commit();
    CHECK(set.committed() == (Numbers{1, 2}) && set.seen == set.committed());
    set.staged.remove(1), set.staged.add(3);
    CHECK(set.wanted() == (Numbers{2, 3}) && set.committed() == (Numbers{1, 2}) && set.seen == set.committed());
    set.commit();
    CHECK(set.committed() == (Numbers{2, 3}) && set.seen == set.committed());
    set.staged.removeAll();
    CHECK(set.wanted().empty() && set.committed() == (Numbers{2, 3}));
    set.staged.add(3);
    set.commit();
    CHECK(set.committed() == (Numbers{3}) && set.seen == set.committed());
}

void aCommitVisitsOnlyWhatChanged() {
    Set set;
    for (int i = 0; i < 10000; i++) set.staged.add(i);
    set.commit();
    CHECK(set.visited == 10000);
    set.commit();
    CHECK(set.visited == 10000);
    set.staged.add(10000), set.staged.remove(5);
    set.commit();
    CHECK(set.visited == 10002);
    set.staged.add(7), set.staged.remove(8), set.staged.add(8), set.staged.add(20000), set.staged.remove(20000), set.staged.remove(30000);
    set.commit();
    CHECK(set.visited == 10002);
}

// A submission still names what was removed after the last commit.
void aMemberLivesUntilItsRemovalIsCommitted() {
    StagedSet<std::shared_ptr<int>> set;
    const auto commit = [&] { set.commit([](const auto &) {}, [](const auto &) {}); };
    std::weak_ptr<int> kept, never;
    {
        const auto one = std::make_shared<int>(1), other = std::make_shared<int>(2);
        kept = one, never = other;
        set.add(one);
        commit();
        set.add(other);
        set.remove(one), set.remove(other);
    }
    CHECK(!kept.expired() && never.expired());
    commit();
    CHECK(kept.expired());
}

void anyOrderOfCalls() {
    std::mt19937 random(1);
    Set set;
    Numbers wanted, committed;
    for (int i = 0; i < 100000; i++) {
        const int member = int(random() % 16);
        switch (random() % 64) {
        case 0: set.staged.removeAll(), wanted.clear(); break;
        case 1 ... 8: set.commit(), committed = wanted; break;
        case 9 ... 36: set.staged.add(member), wanted.insert(member); break;
        default: set.staged.remove(member), wanted.erase(member);
        }
        CHECK(set.wanted() == wanted && set.committed() == committed && set.seen == committed);
    }
}

}  // namespace

int main() {
    changesWaitForACommit();
    aCommitVisitsOnlyWhatChanged();
    aMemberLivesUntilItsRemovalIsCommitted();
    anyOrderOfCalls();
    puts("residency: ok");
}
