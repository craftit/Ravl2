// Creates optimisers only by name, as a program driven by a config file would. It references no optimiser
// class, so in a static build only initOptimise() pulls their registrations in (GAP-3). Built with
// -DRAVL2_SKIP_INIT_OPTIMISE it shows what goes missing without it.
#include <cstdio>
#include <memory>
#include "Ravl2/Configuration.hh"
#include "Ravl2/Optimise/Optimise.hh"

int main()
{
#ifndef RAVL2_SKIP_INIT_OPTIMISE
  Ravl2::initOptimise();
#endif
  int failures = 0;
  for(const char *name : {"BayesianOptimise", "RandomSearchOptimise", "ParticleSwarmOptimise", "OptimisePowell", "OptimiseBobyqa", "CmaesOptimise"}) {
    auto config = Ravl2::Configuration::fromJSONString(std::string(R"({"optimiser": {"_type": ")") + name + "\"}}");
    std::shared_ptr<Ravl2::Optimise> optimiser;
    try {
      config.useComponent("optimiser", "optimiser", optimiser);
    } catch(const std::exception &e) {
      std::printf("%s: %s\n", name, e.what());
    }
    std::printf("%s: %s\n", name, optimiser ? "created" : "MISSING");
    failures += optimiser ? 0 : 1;
  }
  return failures;
}
