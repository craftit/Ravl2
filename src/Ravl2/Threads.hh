//! @file
//! @brief How many threads Ravl2's own parallel loops use, process-wide.
//!
//! Loops whose thread count is "0 = default" (depth fusion and view counts, DepthFusionOptions::mThreads;
//! SparseLM::setThreads(0), whose own default is 1) take defaultThreads(). An application that runs its own thread pool can set one budget at start-up, as it would for
//! OpenBLAS or OpenCV; a count given explicitly in a call still wins.
//! @code
//! Ravl2::setDefaultThreads(1);   // in a worker pool: Ravl2's loops stay on the calling thread
//! @endcode
//! A cap applies per call: several threads calling at once each use up to that many.
//!
//! Not covered: the optimisers (RandomSearchOptimise, ParticleSwarmOptimise, BayesianOptimise) have their own
//! maxThreads, where 0 means single-threaded; availableCpus() caps it.

#pragma once

namespace Ravl2
{
  //! The CPUs the calling thread may run on: its affinity (sched_getaffinity) on Linux, so a thread pinned to a
  //! set of CPUs sees that set; elsewhere std::thread::hardware_concurrency(). At least 1. Thread-safe.
  //! A CPU quota (a cgroup's cpu.max, as `docker --cpus` sets) isn't counted: a container limited to 2 CPUs' time
  //! on a 32-CPU machine sees 32. Set setDefaultThreads() there.
  [[nodiscard]] unsigned availableCpus();

  //! @brief Set the thread count of Ravl2's loops whose count is 0: 1 keeps them on the calling thread (no thread
  //! is started); 0 goes back to availableCpus() of the calling thread. Thread-safe.
  void setDefaultThreads(unsigned threads);

  //! What a count of 0 means now: the count set by setDefaultThreads(), or availableCpus(). Thread-safe.
  [[nodiscard]] unsigned defaultThreads();

  //! A requested count resolved: 'requested' if not 0, else defaultThreads().
  [[nodiscard]] inline unsigned threadsFor(unsigned requested)
  {
    return requested != 0 ? requested : defaultThreads();
  }
}// namespace Ravl2
