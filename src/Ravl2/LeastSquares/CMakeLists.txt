include(GenerateExportHeader)

add_library (Ravl2LeastSquares
  LeastSquares.cc
  SparseLM.cc SparseLM.hh
  Manifold.hh
  RobustKernel.hh
  LevenbergMarquardt.hh
  Residuals.hh
  CheckJacobian.hh
  NumericJacobian.hh
  Ransac.hh
  FundamentalMatrix.hh
  EssentialMatrix.cc EssentialMatrix.hh
  CameraIntrinsics.hh
  FitRobust.hh
  TwoViewStart.cc TwoViewStart.hh
  PoseFromPoints.cc PoseFromPoints.hh
  ManyViewStart.cc ManyViewStart.hh
  RotationAveraging.cc RotationAveraging.hh
)

add_library(ravl2::Ravl2LeastSquares ALIAS Ravl2LeastSquares)

target_link_libraries(Ravl2LeastSquares PRIVATE RAVL2_options RAVL2_warnings)
target_link_libraries(Ravl2LeastSquares PUBLIC Ravl2Core Ravl2Math Ravl2Geometry Ravl2x3D)

target_include_directories(Ravl2LeastSquares ${WARNING_GUARD} PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/src>
        $<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/include>
)

target_compile_features(Ravl2LeastSquares PUBLIC cxx_std_23)

set_target_properties(
        Ravl2LeastSquares
        PROPERTIES VERSION ${PROJECT_VERSION}
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN YES)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(Ravl2LeastSquares PUBLIC SAMPLE_LIBRARY_STATIC_DEFINE)
endif()

# CHOLMOD (SuiteSparse) factorises SparseLM's large sparse systems several times faster than Eigen's own sparse
# Cholesky. It is OFF by default because of its licence: the supernodal module used here is GPL (the rest of
# CHOLMOD is LGPL), so a program linked with it must be distributed under the GPL. Its speed and results also
# depend on the BLAS it is built on.
option(RAVL2_WITH_CHOLMOD "Use CHOLMOD (SuiteSparse, GPL supernodal module) for SparseLM's sparse factorisation" OFF)
if(RAVL2_WITH_CHOLMOD AND NOT RAVL2_MIN_DEPS)
    find_package(CHOLMOD CONFIG QUIET)
    if(TARGET SuiteSparse::CHOLMOD)
        message(STATUS "Ravl2LeastSquares: using CHOLMOD for sparse factorisation (GPL supernodal module)")
        target_link_libraries(Ravl2LeastSquares PUBLIC SuiteSparse::CHOLMOD)
        target_compile_definitions(Ravl2LeastSquares PUBLIC RAVL2_HAVE_CHOLMOD=1)
    else()
        message(WARNING "RAVL2_WITH_CHOLMOD is ON but CHOLMOD was not found: SparseLM will use Eigen's sparse Cholesky")
    endif()
endif()
