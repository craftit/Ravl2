#include <atomic>
#include <thread>
#ifdef __linux__
#include <sched.h>
#endif
#include "Ravl2/Threads.hh"

namespace Ravl2
{
  namespace
  {
    std::atomic<unsigned> gDefaultThreads {0};
  }

  unsigned availableCpus()
  {
#ifdef __linux__
    cpu_set_t set;
    CPU_ZERO(&set);
    if(sched_getaffinity(0, sizeof(set), &set) == 0) {
      const int count = CPU_COUNT(&set);
      if(count > 0)
        return unsigned(count);
    }
#endif
    const unsigned cores = std::thread::hardware_concurrency();
    return cores > 0 ? cores : 1u;
  }

  void setDefaultThreads(unsigned threads)
  {
    gDefaultThreads.store(threads, std::memory_order_relaxed);
  }

  unsigned defaultThreads()
  {
    const unsigned set = gDefaultThreads.load(std::memory_order_relaxed);
    return set != 0 ? set : availableCpus();
  }
}// namespace Ravl2
