// -*- mode: c++; c-basic-offset:4 -*-

// This file is part of the BES

// Copyright (c) 2025 OPeNDAP, Inc.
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

#ifndef _thread_count_h
#define _thread_count_h 1

#include <chrono>
#include <future>
#include <list>
#include <mutex>
#include <utility>

#include "BESInternalError.h"

namespace dmrpp {

/**
 * @brief Bounded launcher for std::async() threads.
 *
 * A ThreadCount limits how many threads started through it run at the same time.
 * A slot is taken in start_future() and is given back by a guard inside the thread
 * when the task returns or throws. Because the slot is released by the thread itself,
 * no exception path in the caller can leak a slot, and the caller never has to
 * adjust the count by hand.
 *
 * This is an improvement for the exception handling compared with original get_next_future code. KY 2026-12-22
 * Typical use:
 * @code
 * std::list<std::future<bool>> futures;
 * try {
 *     while (!work.empty() || !futures.empty()) {
 *         while (!work.empty() && tc.start_future(futures, make_task(work.front())))
 *             work.pop();
 *         if (!futures.empty())
 *             tc.wait_for_one(futures, std::chrono::milliseconds(1));
 *     }
 * } catch (...) {
 *     tc.release_all_threads(futures);
 *     throw;
 * }
 * @endcode
 */
class ThreadCount {

private:
    unsigned long tc_count = 0;
    unsigned long tc_max_num_threads;
    mutable std::mutex tc_mtx;

    void release_thread_slot() {
        std::lock_guard<std::mutex> tc_lock(tc_mtx);
        if (tc_count > 0)
            tc_count--;
    }

    // Gives the slot back when the thread's task returns or throws.
    struct SlotGuard {
        ThreadCount *tc;
        ~SlotGuard() { tc->release_thread_slot(); }
    };

public:
    explicit ThreadCount(unsigned long max_num_threads) : tc_max_num_threads(max_num_threads) {}

    ThreadCount(const ThreadCount &) = delete;
    ThreadCount &operator=(const ThreadCount &) = delete;

    /// Change the limit. Threads already running are not affected.
    void set_max_num_threads(unsigned long max_num_threads) {
        std::lock_guard<std::mutex> tc_lock(tc_mtx);
        tc_max_num_threads = max_num_threads;
    }

    unsigned long get_max_num_threads() const {
        std::lock_guard<std::mutex> tc_lock(tc_mtx);
        return tc_max_num_threads;
    }

    /// Number of threads started through this object that have not finished yet.
    unsigned long get_thread_count() const {
        std::lock_guard<std::mutex> tc_lock(tc_mtx);
        return tc_count;
    }

    /**
     * @brief Start task in a new thread if a slot is free.
     *
     * @param futures The future for the new thread is appended here.
     * @param task A callable returning bool. It is moved into the thread.
     * @return true if the thread was started, false if all slots are in use
     * (task is discarded; the caller should make a new one later).
     * @exception std::system_error if the thread cannot be created. The slot is
     * given back before the exception propagates.
     */
    template <typename ThreadTask> bool start_future(std::list<std::future<bool>> &futures, ThreadTask task) {
        {
            std::lock_guard<std::mutex> tc_lock(tc_mtx);
            if (tc_count >= tc_max_num_threads)
                return false;
            tc_count++;
        }

        std::future<bool> f;
        try {
            f = std::async(
                std::launch::async,
                [this](ThreadTask t) -> bool {
                    SlotGuard finish_exit{this};
                    return t();
                },
                std::move(task));
        } catch (...) {
            // No thread was created, so no SlotGuard will run. Give the slot back here.
            release_thread_slot();
            throw;
        }

        // If push_back() throws, f's destructor waits for the thread, whose SlotGuard
        // releases the slot; so no extra release is needed here.
        futures.push_back(std::move(f));
        return true;
    }

    /**
     * @brief Wait until one future in futures is ready, collect it and remove it.
     *
     * All futures are checked without waiting first; if none is ready, waits up to
     * timeout on the oldest one and checks again. A finished thread is therefore
     * noticed within about one timeout, however many futures are in the list.
     *
     * @return true if a future was collected, false if futures was empty.
     * @exception BESInternalError if the task returned false. Any exception thrown by
     * the task is rethrown. In both cases the collected future is already removed.
     */
    template <typename Rep, typename Period>
    bool wait_for_one(std::list<std::future<bool>> &futures, const std::chrono::duration<Rep, Period> &timeout) {
        while (!futures.empty()) {
            for (auto it = futures.begin(); it != futures.end(); ++it) {
                if (!it->valid()) {
                    futures.erase(it);
                    return true;
                }
                // Check whether a future is finished without waiting. If the future is finished, erase it.
                if (it->wait_for(std::chrono::seconds(0)) != std::future_status::timeout) {
                    std::future<bool> done = std::move(*it);
                    futures.erase(it);
                    if (!done.get())
                        throw BESInternalError("A parallel thread task failed.", __FILE__, __LINE__);
                    return true;
                }
            }
            futures.front().wait_for(timeout);
        }
        return false;
    }

    /**
     * @brief Wait for every remaining thread and drop its result.
     *
     * Use on the error path so no thread outlives the data it works on.
     * Exceptions from the threads are discarded; their slots are already
     * released by their SlotGuard.
     */
    static void release_all_threads(std::list<std::future<bool>> &futures) {
        while (!futures.empty()) {
            try {
                if (futures.back().valid())
                    futures.back().get();
            }
            catch (...) {
            }
            futures.pop_back();
        }
    }
};

} // namespace dmrpp

#endif // _thread_count_h
