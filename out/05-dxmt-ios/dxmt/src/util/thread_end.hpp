// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 07 clarification 10: a device's threads end before its DLLs go. A program may release
// its device and then unload d3d9.dll (a launcher does); a thread the device started that is
// still running then runs into the unmapped image. So:
// - EndThread: the threads a device started are joined when it goes (its last Release), before
//   that returns. A thread can't wait for itself: when the device goes on one of its own
//   threads, that thread is let go instead, and the DLL holding this code (d3d9.dll in the
//   Direct3D 9 build) and winemetal.dll are pinned so the program can't unload them under it.
//   That is logged once per process.
// - HeldWorker: a thread that serves whoever holds it (the [dxmt-mem] report thread serves the
//   command queues). The first hold starts it; the last drop asks it to stop and joins it
//   before returning; a later hold starts a new one. Its body waits on a WorkerStop in place of
//   a sleep, so a stop takes effect at once.
#pragma once

#include "log/log.hpp"
#include "thread.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <initializer_list>
#include <mutex>
#include <string>
#include <utility>

namespace dxmt {

enum class ThreadEnd { NotRunning, Joined, LetGo };

inline const char *
ThreadEndName(ThreadEnd end) {
  switch (end) {
  case ThreadEnd::NotRunning:
    return "not running";
  case ThreadEnd::Joined:
    return "joined";
  case ThreadEnd::LetGo:
    return "let go";
  }
  return "?";
}

/* "dxmt: command queue destroyed: encode joined, finish joined, event listener joined" */
inline std::string
ThreadsEndedLine(const char *what, std::initializer_list<std::pair<const char *, ThreadEnd>> ends) {
  std::string line = std::string("dxmt: ") + what + ":";
  const char *separator = " ";
  for (const auto &end : ends) {
    line += separator;
    line += end.first;
    line += " ";
    line += ThreadEndName(end.second);
    separator = ", ";
  }
  return line;
}

/* Joins `thread` unless it is the calling thread, which is let go (detached) and reported to
   `keep(name)`. Thread needs joinable(), is_current(), join() and detach(). */
template <typename Thread, typename Keep>
ThreadEnd
EndThreadWith(Thread &thread, const char *name, Keep &&keep) {
  if (!thread.joinable())
    return ThreadEnd::NotRunning;
  if (thread.is_current()) {
    thread.detach();
    keep(name);
    return ThreadEnd::LetGo;
  }
  thread.join();
  return ThreadEnd::Joined;
}

/* A thread released its own device and was let go: pin this module and winemetal.dll so the
   code it still runs stays mapped, and say so once per process. Outside PE builds the code
   lives in the app and can't be unloaded: only the line. */
inline void
KeepModulesForThread(const char *name) {
  static std::atomic<bool> kept{false};
  if (kept.exchange(true))
    return;
#ifdef _WIN32
  std::string self_name = "this module";
  HMODULE self = nullptr;
  if (::GetModuleHandleExA(
          GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
          reinterpret_cast<LPCSTR>(&KeepModulesForThread), &self
      ) &&
      self) {
    char path[MAX_PATH];
    DWORD length = ::GetModuleFileNameA(self, path, DWORD(sizeof(path)));
    if (length && length < sizeof(path)) {
      const char *base = path;
      for (const char *p = path; *p; p++) {
        if (*p == '\\' || *p == '/')
          base = p + 1;
      }
      self_name = base;
    }
  }
  HMODULE metal = nullptr;
  const bool metal_pinned = ::GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN, "winemetal.dll", &metal) && metal;
  Logger::warn(
      std::string("dxmt: the ") + name + " thread released its own device and can't wait for itself; it was let go, " +
      self_name + (metal_pinned ? " and winemetal.dll stay" : " stays") + " loaded (pinned)"
  );
#else
  Logger::warn(
      std::string("dxmt: the ") + name + " thread released its own device and can't wait for itself; it was let go"
  );
#endif
}

template <typename Thread>
ThreadEnd
EndThread(Thread &thread, const char *name) {
  return EndThreadWith(thread, name, KeepModulesForThread);
}

/* What a held worker waits on between its rounds. */
class WorkerStop {
public:
  /* Waits up to `timeout`; true once the worker was asked to stop. */
  bool
  wait(std::chrono::milliseconds timeout) {
    std::unique_lock<dxmt::mutex> lock(m_mutex);
    if (!m_stop)
      (void)m_cond.wait_for(lock, timeout, [this] { return m_stop; });
    return m_stop;
  }

  void
  ask() {
    {
      std::lock_guard<dxmt::mutex> lock(m_mutex);
      m_stop = true;
    }
    m_cond.notify_all();
  }

  void
  reset() {
    std::lock_guard<dxmt::mutex> lock(m_mutex);
    m_stop = false;
  }

private:
  dxmt::mutex m_mutex;
  dxmt::condition_variable m_cond;
  bool m_stop = false;
};

template <typename Thread = dxmt::thread> class HeldWorker {
public:
  using Body = std::function<void(WorkerStop &)>;

  HeldWorker(const char *name, Body body) : m_name(name), m_body(std::move(body)) {}
  HeldWorker(const HeldWorker &) = delete;
  HeldWorker &operator=(const HeldWorker &) = delete;

  /* The first holder starts the thread. */
  void
  hold() {
    std::lock_guard<dxmt::mutex> lock(m_mutex);
    if (m_holders++ == 0) {
      m_stop.reset();
      m_thread = Thread([this] { m_body(m_stop); });
      m_starts++;
    }
  }

  /* The last holder asks the thread to stop and waits for it to end: true when this call did.
     A drop without a hold does nothing. */
  bool
  drop() {
    std::lock_guard<dxmt::mutex> lock(m_mutex);
    if (m_holders == 0 || --m_holders != 0)
      return false;
    m_stop.ask();
    EndThread(m_thread, m_name);
    return true;
  }

  unsigned
  holders() {
    std::lock_guard<dxmt::mutex> lock(m_mutex);
    return m_holders;
  }

  unsigned
  starts() {
    std::lock_guard<dxmt::mutex> lock(m_mutex);
    return m_starts;
  }

private:
  const char *m_name;
  Body m_body;
  dxmt::mutex m_mutex;
  WorkerStop m_stop;
  Thread m_thread;
  unsigned m_holders = 0;
  unsigned m_starts = 0;
};

} // namespace dxmt
