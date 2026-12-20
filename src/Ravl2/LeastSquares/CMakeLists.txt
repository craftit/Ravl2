include(GenerateExportHeader)

add_library (Ravl2LeastSquares
  LeastSquares.cc
  Manifold.hh
  RobustKernel.hh
  LevenbergMarquardt.hh
  Residuals.hh
  CheckJacobian.hh
  Ransac.hh
  FitRobust.hh
)

add_library(ravl2::Ravl2LeastSquares ALIAS Ravl2LeastSquares)

target_link_libraries(Ravl2LeastSquares PRIVATE RAVL2_options RAVL2_warnings)
target_link_libraries(Ravl2LeastSquares PUBLIC Ravl2Core Ravl2Math Ravl2Geometry)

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
