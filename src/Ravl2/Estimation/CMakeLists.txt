include(GenerateExportHeader)

add_library (Ravl2Estimation
  KalmanFilter.cc KalmanFilter.hh
  MotionModels.hh
  ImuModel.hh
)

add_library(ravl2::Ravl2Estimation ALIAS Ravl2Estimation)

target_link_libraries(Ravl2Estimation PRIVATE RAVL2_options RAVL2_warnings)
target_link_libraries(Ravl2Estimation PUBLIC Ravl2Core Ravl2Math Ravl2Geometry Ravl2LeastSquares)

target_include_directories(Ravl2Estimation ${WARNING_GUARD} PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/src>
        $<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/include>
)

target_compile_features(Ravl2Estimation PUBLIC cxx_std_23)

set_target_properties(
        Ravl2Estimation
        PROPERTIES VERSION ${PROJECT_VERSION}
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN YES)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(Ravl2Estimation PUBLIC SAMPLE_LIBRARY_STATIC_DEFINE)
endif()
