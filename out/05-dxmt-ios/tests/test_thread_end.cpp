// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 07 clarification 10: a device's threads end before its DLLs go (util/thread_end.hpp,
// dxmt_tasks.hpp). The threads are modelled with this tree's dxmt::thread (std::thread on the
// host): the last release joins every thread the device started before it returns, so nothing
// runs after it; a thread that releases its own device is let go and the modules kept, logged
// once; the report thread runs while a queue holds it and is joined by the last drop.

#include "test_common.hpp"

#include "dxmt_tasks.hpp"
#include "thread_end.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {
std::mutex g_log_mutex;
std::vector<std::string> g_warnings; /* the shim's own warnings land here too (SetThreadPriority) */

/* the keep lines among the warnings */
size_t
KeepLines() {
  std::lock_guard<std::mutex> lock(g_log_mutex);
  size_t n = 0;
  for (const auto &w : g_warnings)
    n += w.find("released its own device") != std::string::npos;
  return n;
}

void
ClearWarnings() {
  std::lock_guard<std::mutex> lock(g_log_mutex);
  g_warnings.clear();
}
} // namespace

void
dxmt::Logger::warn(const std::string &message) {
  std::lock_guard<std::mutex> lock(g_log_mutex);
  g_warnings.push_back(message);
}

using dxmt::EndThreadWith;
using dxmt::HeldWorker;
using dxmt::ThreadEnd;
using dxmt::WorkerStop;

namespace {

void
Pause(int ms) {
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

struct FakeKeep {
  unsigned calls = 0;
  std::string name;
  void
  operator()(const char *n) {
    calls++;
    name = n;
  }
};

void
TestEndThread() {
  FakeKeep keep;
  auto keep_ref = [&keep](const char *n) { keep(n); };

  dxmt::thread none;
  CHECK(EndThreadWith(none, "none", keep_ref) == ThreadEnd::NotRunning);

  std::atomic<bool> finished{false};
  dxmt::thread worker([&finished] {
    Pause(20);
    finished = true;
  });
  CHECK(EndThreadWith(worker, "worker", keep_ref) == ThreadEnd::Joined);
  CHECK(finished.load()); // joined: the body ended before the call returned
  CHECK(!worker.joinable());
  CHECK_EQ(keep.calls, 0);

  /* a thread ending itself: it can't be joined, it is let go and reported */
  dxmt::thread self;
  std::promise<void> assigned;
  std::shared_future<void> assigned_f = assigned.get_future().share();
  std::promise<ThreadEnd> result;
  std::future<ThreadEnd> result_f = result.get_future();
  self = dxmt::thread([&] {
    assigned_f.wait();
    result.set_value(EndThreadWith(self, "encode", keep_ref));
  });
  assigned.set_value();
  CHECK(result_f.get() == ThreadEnd::LetGo);
  CHECK_EQ(keep.calls, 1);
  CHECK(keep.name == "encode");
  CHECK(!self.joinable());
  Pause(20); // the detached thread returns from its body

  CHECK(std::string(dxmt::ThreadEndName(ThreadEnd::Joined)) == "joined");
  CHECK(std::string(dxmt::ThreadEndName(ThreadEnd::LetGo)) == "let go");
  CHECK(std::string(dxmt::ThreadEndName(ThreadEnd::NotRunning)) == "not running");
  CHECK(
      dxmt::ThreadsEndedLine(
          "command queue destroyed",
          {{"encode", ThreadEnd::Joined}, {"finish", ThreadEnd::LetGo}, {"event listener", ThreadEnd::NotRunning}}
      ) == "dxmt: command queue destroyed: encode joined, finish let go, event listener not running"
  );
}

void
TestKeepModulesOnce() {
  ClearWarnings();
  dxmt::KeepModulesForThread("finish");
  dxmt::KeepModulesForThread("encode");
  CHECK_EQ(KeepLines(), 1); // once per process
  std::lock_guard<std::mutex> lock(g_log_mutex);
  CHECK(!g_warnings.empty() && g_warnings[0] ==
        "dxmt: the finish thread released its own device and can't wait for itself; it was let go");
}

void
TestWorkerStop() {
  WorkerStop stop;
  auto t0 = std::chrono::steady_clock::now();
  CHECK(!stop.wait(std::chrono::milliseconds(10)));
  CHECK(std::chrono::steady_clock::now() - t0 >= std::chrono::milliseconds(5));
  stop.ask();
  t0 = std::chrono::steady_clock::now();
  CHECK(stop.wait(std::chrono::milliseconds(5000))); // asked: at once
  CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(1000));
  stop.reset();
  CHECK(!stop.wait(std::chrono::milliseconds(1)));

  /* a waiter wakes when asked, long before its timeout */
  WorkerStop stop2;
  std::atomic<bool> woke{false};
  std::thread waiter([&] { woke = stop2.wait(std::chrono::milliseconds(10000)); });
  Pause(20);
  t0 = std::chrono::steady_clock::now();
  stop2.ask();
  waiter.join();
  CHECK(woke.load());
  CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(2000));
}

std::atomic<unsigned> g_rounds{0};
std::atomic<int> g_inside{0};

void
ReportBody(WorkerStop &stop) {
  g_inside++;
  do
    g_rounds++;
  while (!stop.wait(std::chrono::milliseconds(2)));
  g_inside--;
}

void
TestHeldWorker() {
  HeldWorker<> worker("report", ReportBody);
  CHECK(!worker.drop()); // a drop without a hold does nothing
  CHECK_EQ(worker.starts(), 0);

  worker.hold();
  worker.hold(); // a second holder: still one thread
  CHECK_EQ(worker.starts(), 1);
  CHECK_EQ(worker.holders(), 2);
  for (int i = 0; i < 200 && g_rounds.load() < 3; i++)
    Pause(5);
  CHECK(g_rounds.load() >= 3);

  CHECK(!worker.drop()); // not the last holder: the thread goes on
  unsigned before = g_rounds.load();
  for (int i = 0; i < 200 && g_rounds.load() < before + 3; i++)
    Pause(5);
  CHECK(g_rounds.load() >= before + 3);

  CHECK(worker.drop()); // the last: stopped and joined before it returns
  CHECK_EQ(g_inside.load(), 0);
  unsigned after = g_rounds.load();
  Pause(30);
  CHECK_EQ(g_rounds.load(), after); // nothing runs after the last drop
  CHECK_EQ(worker.holders(), 0);

  worker.hold(); // a later holder starts a new thread
  CHECK_EQ(worker.starts(), 2);
  for (int i = 0; i < 200 && g_rounds.load() < after + 3; i++)
    Pause(5);
  CHECK(g_rounds.load() >= after + 3);
  CHECK(worker.drop());
  CHECK_EQ(g_inside.load(), 0);
}

/* A device modelled on the Direct3D 9 one: a queue with three threads waiting for work and two
   compile workers (a real task_scheduler, whose shutdown now ends them with EndThread), all
   started at creation, plus the report thread the queues hold. The queue and report threads
   count themselves alive from their first to their last instruction. */
std::atomic<int> g_alive{0};
HeldWorker<> g_report("dxmt-mem-report", [](WorkerStop &stop) {
  g_alive++;
  while (!stop.wait(std::chrono::milliseconds(2))) {
  }
  g_alive--;
});

struct NoTask {};
} // namespace

template <> struct dxmt::task_trait<NoTask *> {
  NoTask *
  run_task(NoTask *task) {
    return task;
  }
  bool
  get_done(NoTask *) {
    return true;
  }
  void
  set_done(NoTask *) {}
};

namespace {

class FakeDevice {
public:
  FakeDevice() {
    for (auto *t : {&m_encode, &m_finish, &m_listener})
      *t = dxmt::thread([this] {
        g_alive++;
        while (!m_stopped.load())
          Pause(1);
        g_alive--;
      });
    g_report.hold();
  }

  unsigned
  AddRef() {
    return ++m_refs;
  }

  unsigned
  Release() {
    unsigned refs = --m_refs;
    if (refs == 0)
      delete this;
    return refs;
  }

  std::vector<ThreadEnd> *ends = nullptr;

private:
  ~FakeDevice() {
    m_stopped = true;
    m_compile.shutdown();
    for (auto *t : {&m_encode, &m_finish, &m_listener}) {
      ThreadEnd end = dxmt::EndThread(*t, "queue");
      if (ends)
        ends->push_back(end);
    }
    g_report.drop();
  }

  std::atomic<unsigned> m_refs{1};
  std::atomic<bool> m_stopped{false};
  dxmt::thread m_encode, m_finish, m_listener;
  dxmt::task_scheduler<NoTask *> m_compile;
};

void
TestLastReleaseJoins() {
  ClearWarnings();
  auto *a = new FakeDevice();
  auto *b = new FakeDevice();
  for (int i = 0; i < 400 && g_alive.load() < 7; i++)
    Pause(5);
  CHECK_EQ(g_alive.load(), 7); // 3 + 3 queue threads and one report thread
  CHECK_EQ(g_report.starts(), 1);

  std::vector<ThreadEnd> ends;
  a->ends = &ends;
  a->AddRef();
  CHECK_EQ(a->Release(), 1); // not the last: nothing stops
  CHECK_EQ(g_alive.load(), 7);
  CHECK_EQ(a->Release(), 0); // the last: its threads end before Release returns
  CHECK_EQ(g_alive.load(), 4);
  CHECK_EQ(ends.size(), 3);
  for (ThreadEnd end : ends)
    CHECK(end == ThreadEnd::Joined);
  CHECK_EQ(g_report.holders(), 1); // the other device still holds the report thread

  CHECK_EQ(b->Release(), 0); // the last device: its threads and the report thread end
  CHECK_EQ(g_alive.load(), 0);
  CHECK_EQ(g_report.holders(), 0);
  Pause(20);
  CHECK_EQ(g_alive.load(), 0); // nothing runs after the last Release
  CHECK_EQ(KeepLines(), 0);    // every thread joined: nothing let go

  /* a new device after them starts the report thread again */
  auto *c = new FakeDevice();
  for (int i = 0; i < 400 && g_alive.load() < 4; i++)
    Pause(5);
  CHECK_EQ(g_alive.load(), 4);
  CHECK_EQ(g_report.starts(), 2);
  CHECK_EQ(c->Release(), 0);
  CHECK_EQ(g_alive.load(), 0);
}

} // namespace

int
main() {
  TestEndThread();
  TestKeepModulesOnce();
  TestWorkerStop();
  TestHeldWorker();
  TestLastReleaseJoins();
  std::printf("test_thread_end: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
