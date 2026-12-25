#include <atomic>
#include <mutex>
#include <set>
#include <thread>
#include <catch2/catch_test_macros.hpp>
#ifdef __linux__
#include <sched.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include "Ravl2/Threads.hh"
#include "Ravl2/3D/VoxelGrid.hh"

namespace
{
  using namespace Ravl2;

  //! How many threads projectVoxels() called back from, for a camera that sees the whole grid.
  size_t threadsUsed(unsigned requested)
  {
    auto [frame, range] = VoxelFrame::covering(toPoint<float>(-1.0f, -1.0f, -1.0f), toPoint<float>(1.0f, 1.0f, 1.0f), 0.0125f);// 161^3
    const PinholeCamera0<float> camera = PinholeCamera0<float>::fromParameters<CameraCoordinateSystemT::OpenCV>(
      500.0f, 500.0f, 100.0f, 100.0f, Matrix<float, 3, 3>::Identity(), toVector<float>(0.0f, 0.0f, 5.0f), IndexRange<2>({{0, 999}, {0, 999}}));
    static std::atomic<unsigned> callNumber {0};
    const unsigned call = ++callNumber;// each thread notes itself once per call
    std::mutex mutex;
    std::set<std::thread::id> ids;
    size_t calls = 0;
    projectVoxels(frame, range, camera, IndexRange<2>({{0, 999}, {0, 999}}), 0.05f, [&](const Index<3> &, const Index<2> &, float) {
      thread_local unsigned noted = 0;
      if(noted != call) {
        noted = call;
        std::lock_guard lock(mutex);
        ids.insert(std::this_thread::get_id());
      }
      std::lock_guard lock(mutex);
      calls++;
    }, requested);
    CHECK(calls == range.elements());
    return ids.size();
  }
}// namespace

TEST_CASE("The process-wide thread count is used where a count of 0 asks for the default")
{
  REQUIRE(availableCpus() >= 1);
  setDefaultThreads(3);
  CHECK(defaultThreads() == 3);
  CHECK(threadsFor(0) == 3);
  CHECK(threadsFor(5) == 5);
  CHECK(threadsUsed(0) == 3);
  setDefaultThreads(1);
  CHECK(threadsUsed(0) == 1);
  // An explicit count wins.
  CHECK(threadsUsed(2) == 2);
  setDefaultThreads(0);
  CHECK(defaultThreads() == availableCpus());
}

#ifdef __linux__
TEST_CASE("availableCpus is the CPUs the calling thread may run on")
{
  // A thread pinned to one CPU, as a pool's worker may be, sees one.
  unsigned seen = 0;
  bool pinned = false;
  std::thread([&]() {
    cpu_set_t set;
    CPU_ZERO(&set);
    if(sched_getaffinity(0, sizeof(set), &set) != 0)
      return;
    size_t first = CPU_SETSIZE;
    for(size_t c = 0; c < CPU_SETSIZE && first == CPU_SETSIZE; c++)
      if(CPU_ISSET(c, &set))
        first = c;
    if(first == CPU_SETSIZE)
      return;
    cpu_set_t one;
    CPU_ZERO(&one);
    CPU_SET(first, &one);
    if(sched_setaffinity(0, sizeof(one), &one) != 0)
      return;
    pinned = true;
    seen = availableCpus();
  }).join();
  REQUIRE(pinned);
  CHECK(seen == 1);
}
#endif

#ifdef __linux__
TEST_CASE("projectVoxels does a slab itself when its thread can't be started")
{
  // In a child process that may start no threads (RLIMIT_NPROC below the processes its user has), every voxel must
  // still be visited, once. Skipped where the limit doesn't hold (root).
  const pid_t child = fork();
  REQUIRE(child >= 0);
  if(child == 0) {
    const rlimit none {0, 0};
    if(setrlimit(RLIMIT_NPROC, &none) != 0)
      _exit(2);
    try {
      std::thread([]() {}).join();
      _exit(2);// threads still start: nothing to test
    } catch(const std::system_error &) {
    }
    auto [frame, range] = VoxelFrame::covering(toPoint<float>(-1.0f, -1.0f, -1.0f), toPoint<float>(1.0f, 1.0f, 1.0f), 0.0125f);// 161^3
    const PinholeCamera0<float> camera = PinholeCamera0<float>::fromParameters<CameraCoordinateSystemT::OpenCV>(
      500.0f, 500.0f, 100.0f, 100.0f, Matrix<float, 3, 3>::Identity(), toVector<float>(0.0f, 0.0f, 5.0f), IndexRange<2>({{0, 999}, {0, 999}}));
    Array<uint8_t, 3> seen(range);
    try {
      projectVoxels(frame, range, camera, IndexRange<2>({{0, 999}, {0, 999}}), 0.05f,
                    [&](const Index<3> &voxel, const Index<2> &, float) { seen[voxel]++; }, 2);
    } catch(...) {
      _exit(3);
    }
    for(const auto v : seen)
      if(v != 1)
        _exit(4);
    _exit(0);
  }
  int status = 0;
  REQUIRE(waitpid(child, &status, 0) == child);
  REQUIRE(WIFEXITED(status));
  if(WEXITSTATUS(status) == 2)
    SKIP("Threads can still be started under RLIMIT_NPROC 0 here");
  CHECK(WEXITSTATUS(status) == 0);
}
#endif
