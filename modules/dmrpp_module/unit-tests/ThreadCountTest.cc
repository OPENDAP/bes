// -*- mode: c++; c-basic-offset:4 -*-

// This file is part of the BES

// Copyright (c) 2026 OPeNDAP, Inc.
//
// This library is free software; you can redistribute it and/or
// modify it under the terms of the GNU Lesser General Public
// License as published by the Free Software Foundation; either
// version 2.1 of the License, or (at your option) any later version.
//
// This library is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
// Lesser General Public License for more details.
//
// You should have received a copy of the GNU Lesser General Public
// License along with this library; if not, write to the Free Software
// Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
//
// You can contact OPeNDAP, Inc. at PO Box 112, Saunderstown, RI. 02874-0112.

// Tests for ThreadCount.h, the bounded std::async() launcher used by the DMR++
// compute threads (SuperChunk.cc).
//
// Tasks that must stay running are blocked on a "gate" (a shared_future that the
// test releases), so the tests do not depend on sleeps or timing. Each gate wait
// has a long safety timeout so a broken ThreadCount fails the test instead of
// hanging it.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <list>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <type_traits>
#include <vector>

#include <cppunit/TextTestRunner.h>
#include <cppunit/extensions/TestFactoryRegistry.h>
#include <cppunit/extensions/HelperMacros.h>

#include "BESInternalError.h"
#include "ThreadCount.h"

#include "modules/common/run_tests_cppunit.h"

using namespace std;

#define prolog std::string("ThreadCountTest::").append(__func__).append("() - ")

namespace dmrpp {

// A ThreadCount holds the bookkeeping for running threads; it must not be copied.
static_assert(!std::is_copy_constructible<ThreadCount>::value, "ThreadCount must not be copy constructible");
static_assert(!std::is_copy_assignable<ThreadCount>::value, "ThreadCount must not be copy assignable");

namespace {

const std::chrono::milliseconds POLL(1);
const std::chrono::seconds SAFETY_TIMEOUT(30);

// Lets the test hold tasks running until it calls open().
//
// Declare a Gate AFTER the list of futures whose tasks wait on it. If an assertion
// fails, CppUnit throws and locals are destroyed in reverse order: the Gate's
// destructor then opens it before the futures' destructors wait for their threads.
// Declared the other way round, each blocked thread would hold up the failing test
// for SAFETY_TIMEOUT.
class Gate {
    std::promise<void> d_promise;
    std::shared_future<void> d_future;

public:
    Gate() : d_future(d_promise.get_future().share()) {}
    ~Gate() { open(); }   // never leave a task blocked
    void open() {
        try { d_promise.set_value(); } catch (const std::future_error &) { /* already open */ }
    }
    std::shared_future<void> future() const { return d_future; }
};

// A task that blocks on the gate, then returns result.
struct GatedTask {
    std::shared_future<void> gate;
    bool result;
    bool operator()() const {
        gate.wait_for(SAFETY_TIMEOUT);
        return result;
    }
};

// Wait (bounded) until tc reports count threads in use. A thread releases its slot
// (SlotGuard) before its result is stored, so once a future has been collected the
// count is already down; this loop is a defensive check that also covers threads
// whose futures have not been collected yet.
bool wait_for_thread_count(const ThreadCount &tc, unsigned long count) {
    auto deadline = std::chrono::steady_clock::now() + SAFETY_TIMEOUT;
    while (tc.get_thread_count() != count) {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        std::this_thread::sleep_for(POLL);
    }
    return true;
}

// A callable whose move constructor throws std::system_error on the move with the
// given number (counting from 1). Used to make std::async fail the way it does when
// no thread can be created, at the point where the task is moved into async().
struct ThrowOnMove {
    std::shared_ptr<int> moves;
    int throw_on;
    ThrowOnMove(std::shared_ptr<int> m, int n) : moves(std::move(m)), throw_on(n) {}
    ThrowOnMove(const ThrowOnMove &) = default;
    ThrowOnMove(ThrowOnMove &&rhs) : moves(rhs.moves), throw_on(rhs.throw_on) {
        if (++*moves == throw_on)
            throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
    }
    bool operator()() const { return true; }
};

} // namespace

class ThreadCountTest : public CppUnit::TestFixture {

public:
    ThreadCountTest() = default;
    ~ThreadCountTest() override = default;

    void setUp() override {}
    void tearDown() override {}

    // start_future() takes a slot per thread and refuses once max threads are running.
    void test_start_future_respects_limit() {
        ThreadCount tc(2);
        list<future<bool>> futures;
        Gate gate;   // declared after futures: see the note on Gate

        CPPUNIT_ASSERT(tc.start_future(futures, GatedTask{gate.future(), true}));
        CPPUNIT_ASSERT(tc.start_future(futures, GatedTask{gate.future(), true}));
        CPPUNIT_ASSERT_EQUAL(2UL, tc.get_thread_count());

        CPPUNIT_ASSERT(!tc.start_future(futures, GatedTask{gate.future(), true}));
        CPPUNIT_ASSERT_EQUAL(size_t(2), futures.size());
        CPPUNIT_ASSERT_EQUAL(2UL, tc.get_thread_count());

        gate.open();
        while (!futures.empty())
            CPPUNIT_ASSERT(tc.wait_for_one(futures, POLL));
        CPPUNIT_ASSERT(wait_for_thread_count(tc, 0));
    }

    // A finished thread gives its slot back, so a new thread can start.
    void test_slot_reused_after_thread_finishes() {
        ThreadCount tc(1);
        list<future<bool>> futures;

        for (int i = 0; i < 20; ++i) {
            CPPUNIT_ASSERT(tc.start_future(futures, [] { return true; }));
            CPPUNIT_ASSERT(tc.wait_for_one(futures, POLL));
            CPPUNIT_ASSERT(futures.empty());
            CPPUNIT_ASSERT(wait_for_thread_count(tc, 0));
        }
    }

    void test_wait_for_one_empty_list_returns_false() {
        ThreadCount tc(2);
        list<future<bool>> futures;
        CPPUNIT_ASSERT(!tc.wait_for_one(futures, POLL));
    }

    // wait_for_one() collects whichever thread finished, not only the oldest one.
    void test_wait_for_one_collects_any_ready_future() {
        ThreadCount tc(2);
        list<future<bool>> futures;
        Gate slow_gate;

        CPPUNIT_ASSERT(tc.start_future(futures, GatedTask{slow_gate.future(), true}));   // oldest, stays blocked
        CPPUNIT_ASSERT(tc.start_future(futures, [] { return true; }));                   // finishes at once

        CPPUNIT_ASSERT(tc.wait_for_one(futures, POLL));
        CPPUNIT_ASSERT_EQUAL(size_t(1), futures.size());
        CPPUNIT_ASSERT(wait_for_thread_count(tc, 1));   // the slow one still holds its slot

        slow_gate.open();
        CPPUNIT_ASSERT(tc.wait_for_one(futures, POLL));
        CPPUNIT_ASSERT(futures.empty());
        CPPUNIT_ASSERT(wait_for_thread_count(tc, 0));
    }

    // A task that returns false is reported as BESInternalError, and its future is removed.
    void test_task_returning_false_throws() {
        ThreadCount tc(2);
        list<future<bool>> futures;
        CPPUNIT_ASSERT(tc.start_future(futures, [] { return false; }));

        CPPUNIT_ASSERT_THROW(tc.wait_for_one(futures, POLL), BESInternalError);
        CPPUNIT_ASSERT(futures.empty());
        CPPUNIT_ASSERT(wait_for_thread_count(tc, 0));
    }

    // An exception thrown by a task reaches the caller unchanged, and the slot is released.
    void test_task_exception_propagates_and_releases_slot() {
        ThreadCount tc(2);
        list<future<bool>> futures;
        CPPUNIT_ASSERT(tc.start_future(futures, []() -> bool { throw std::runtime_error("inflate failed"); }));

        CPPUNIT_ASSERT_THROW(tc.wait_for_one(futures, POLL), std::runtime_error);
        CPPUNIT_ASSERT(futures.empty());
        CPPUNIT_ASSERT(wait_for_thread_count(tc, 0));
    }

    // release_all_threads() waits for every thread, drops their results and exceptions,
    // and leaves no slot in use.
    void test_release_all_threads_joins_and_discards_errors() {
        ThreadCount tc(4);
        std::atomic<int> finished(0);   // used by the threads: must outlive futures
        list<future<bool>> futures;
        Gate gate;
        std::shared_future<void> g = gate.future();

        CPPUNIT_ASSERT(tc.start_future(futures, [g, &finished]() -> bool {
            g.wait_for(SAFETY_TIMEOUT); ++finished; return true; }));
        CPPUNIT_ASSERT(tc.start_future(futures, [g, &finished]() -> bool {
            g.wait_for(SAFETY_TIMEOUT); ++finished; return false; }));
        CPPUNIT_ASSERT(tc.start_future(futures, [g, &finished]() -> bool {
            g.wait_for(SAFETY_TIMEOUT); ++finished; throw std::runtime_error("boom"); }));

        gate.open();
        CPPUNIT_ASSERT_NO_THROW(ThreadCount::release_all_threads(futures));
        CPPUNIT_ASSERT(futures.empty());
        CPPUNIT_ASSERT_EQUAL(3, finished.load());
        CPPUNIT_ASSERT(wait_for_thread_count(tc, 0));
    }

    // If std::async cannot start the thread, the slot taken for it is given back.
    void test_async_failure_releases_slot() {
        ThreadCount tc(1);
        list<future<bool>> futures;
        auto moves = std::make_shared<int>(0);

        // Move 1 is into start_future's parameter; move 2 is into std::async.
        ThrowOnMove task(moves, 2);
        CPPUNIT_ASSERT_THROW(tc.start_future(futures, std::move(task)), std::system_error);
        CPPUNIT_ASSERT_EQUAL(2, *moves);   // it failed inside start_future, after the slot was taken
        CPPUNIT_ASSERT(futures.empty());
        CPPUNIT_ASSERT_EQUAL(0UL, tc.get_thread_count());

        // The only slot is still usable.
        CPPUNIT_ASSERT(tc.start_future(futures, [] { return true; }));
        CPPUNIT_ASSERT(tc.wait_for_one(futures, POLL));
        CPPUNIT_ASSERT(wait_for_thread_count(tc, 0));
    }

    // set_max_num_threads() changes the limit for new threads.
    void test_set_max_num_threads() {
        ThreadCount tc(1);
        list<future<bool>> futures;
        Gate gate;

        CPPUNIT_ASSERT_EQUAL(1UL, tc.get_max_num_threads());
        CPPUNIT_ASSERT(tc.start_future(futures, GatedTask{gate.future(), true}));
        CPPUNIT_ASSERT(!tc.start_future(futures, GatedTask{gate.future(), true}));

        tc.set_max_num_threads(3);
        CPPUNIT_ASSERT_EQUAL(3UL, tc.get_max_num_threads());
        CPPUNIT_ASSERT(tc.start_future(futures, GatedTask{gate.future(), true}));
        CPPUNIT_ASSERT(tc.start_future(futures, GatedTask{gate.future(), true}));
        CPPUNIT_ASSERT(!tc.start_future(futures, GatedTask{gate.future(), true}));

        gate.open();
        ThreadCount::release_all_threads(futures);
        CPPUNIT_ASSERT(wait_for_thread_count(tc, 0));
    }

    // A limit of zero never starts a thread.
    void test_zero_limit_never_starts() {
        ThreadCount tc(0);
        list<future<bool>> futures;
        CPPUNIT_ASSERT(!tc.start_future(futures, [] { return true; }));
        CPPUNIT_ASSERT(futures.empty());
        CPPUNIT_ASSERT_EQUAL(0UL, tc.get_thread_count());
    }

    // Several callers sharing one ThreadCount (the SuperChunk.cc pattern) never run more
    // than max threads at once, every task runs once, and no slot is left in use.
    //
    // A ThreadCount that leaked slots would leave every caller unable to start a thread,
    // so all callers share one deadline (SAFETY_TIMEOUT from the start of the test) and
    // give up when it passes; the test then fails instead of hanging. Callers never let
    // an exception escape: that would call std::terminate. Both cases are recorded in
    // flags and checked on the main thread.
    void test_shared_limit_with_concurrent_callers() {
        const unsigned long max_threads = 3;
        const int callers = 4;
        const int tasks_per_caller = 50;

        ThreadCount tc(max_threads);
        std::atomic<int> running(0), peak(0), done(0);
        std::atomic<bool> timed_out(false), caller_failed(false);
        const auto deadline = std::chrono::steady_clock::now() + SAFETY_TIMEOUT;

        auto task = [&running, &peak, &done]() -> bool {
            int now = ++running;
            int seen = peak.load();
            while (now > seen && !peak.compare_exchange_weak(seen, now)) {
            }
            std::this_thread::sleep_for(std::chrono::microseconds(200));
            --running;
            ++done;
            return true;
        };

        auto caller = [&tc, &task, &timed_out, &caller_failed, deadline]() {
            list<future<bool>> futures;
            int remaining = tasks_per_caller;
            try {
                while (remaining > 0 || !futures.empty()) {
                    if (std::chrono::steady_clock::now() > deadline) {
                        timed_out = true;
                        break;
                    }
                    while (remaining > 0 && tc.start_future(futures, task))
                        --remaining;
                    if (!futures.empty())
                        tc.wait_for_one(futures, POLL);
                    else
                        std::this_thread::yield();   // all slots held by other callers
                }
            }
            catch (...) {
                caller_failed = true;
            }
            // After a timeout or an exception, wait for this caller's remaining threads so
            // none outlives the counters it uses. Does nothing when futures is empty.
            ThreadCount::release_all_threads(futures);
        };

        vector<std::thread> threads;
        for (int i = 0; i < callers; ++i)
            threads.emplace_back(caller);
        for (auto &t : threads)
            t.join();

        CPPUNIT_ASSERT_MESSAGE("A caller could not finish before the deadline (slot leak?)", !timed_out.load());
        CPPUNIT_ASSERT_MESSAGE("A caller got an exception from ThreadCount", !caller_failed.load());
        CPPUNIT_ASSERT_EQUAL(callers * tasks_per_caller, done.load());
        CPPUNIT_ASSERT(peak.load() >= 1);
        CPPUNIT_ASSERT(static_cast<unsigned long>(peak.load()) <= max_threads);
        CPPUNIT_ASSERT(wait_for_thread_count(tc, 0));
    }

    CPPUNIT_TEST_SUITE(ThreadCountTest);

    CPPUNIT_TEST(test_start_future_respects_limit);
    CPPUNIT_TEST(test_slot_reused_after_thread_finishes);
    CPPUNIT_TEST(test_wait_for_one_empty_list_returns_false);
    CPPUNIT_TEST(test_wait_for_one_collects_any_ready_future);
    CPPUNIT_TEST(test_task_returning_false_throws);
    CPPUNIT_TEST(test_task_exception_propagates_and_releases_slot);
    CPPUNIT_TEST(test_release_all_threads_joins_and_discards_errors);
    CPPUNIT_TEST(test_async_failure_releases_slot);
    CPPUNIT_TEST(test_set_max_num_threads);
    CPPUNIT_TEST(test_zero_limit_never_starts);
    CPPUNIT_TEST(test_shared_limit_with_concurrent_callers);

    CPPUNIT_TEST_SUITE_END();
};

CPPUNIT_TEST_SUITE_REGISTRATION(ThreadCountTest);

} // namespace dmrpp

int main(int argc, char *argv[]) {
    return bes_run_tests<dmrpp::ThreadCountTest>(argc, argv, "cerr,dmrpp") ? 0 : 1;
}
