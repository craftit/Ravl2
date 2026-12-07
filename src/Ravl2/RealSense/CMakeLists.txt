# Intel RealSense support through librealsense2 (optional: only built when the SDK is found).

message(STATUS "Building Ravl2RealSense")

add_library(Ravl2RealSense
        RealSenseCamera.hh RealSenseCamera.cc
        SensorAttributes.hh SensorAttributes.cc
)

add_library(ravl2::Ravl2RealSense ALIAS Ravl2RealSense)

target_link_libraries(Ravl2RealSense PRIVATE RAVL2_options RAVL2_warnings)
target_link_libraries(Ravl2RealSense PUBLIC Ravl2x3D Ravl2Core realsense2::realsense2)

target_include_directories(Ravl2RealSense ${WARNING_GUARD} PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/src>
        $<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/include>
)

target_compile_features(Ravl2RealSense PUBLIC cxx_std_23)
