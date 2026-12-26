//
// Created by charles galambos on 11/09/2024.
//

#include "Ravl2/Optimise/Optimise.hh"
#include "Ravl2/Optimise/OptimisePowell.hh"
#include "Ravl2/Optimise/OptimiseBobyqa.hh"
#include "Ravl2/Optimise/ParticleSwarmOptimise.hh"
#include "Ravl2/Optimise/BayesianOptimise.hh"
#include "Ravl2/Optimise/RandomSearchOptimise.hh"
#include "Ravl2/Optimise/CmaesOptimise.hh"
#include "Ravl2/Optimise/SampleGenerators.hh"

namespace Ravl2
{
  void initOptimise()
  {
    initOptimisePowell();
    initOptimiseBobyqa();
    initParticleSwarmOptimise();
    initBayesianOptimise();
    initRandomSearchOptimise();
    initCmaesOptimise();
    initSampleGenerators();
  }

  //! Construct from a configuration
  Optimise::Optimise(Configuration &config)
    : mVerbose(config.getBool("verbose", "Verbose logging", false))
  {}

}