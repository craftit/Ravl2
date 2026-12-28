# OpenCV is optional: only the Ravl2OpenCV bridge needs it.
find_package(OpenCV QUIET)
find_package(fmt REQUIRED)
find_package(spdlog REQUIRED)
find_package(cereal REQUIRED)

# RAVL2_MIN_DEPS disables the optional stacks (Qt, dlib, Display) even when they are installed.
if(NOT RAVL2_MIN_DEPS)
  find_package(dlib QUIET)
  find_package(Qt5 QUIET)
endif()
find_package(OpenGL QUIET)

add_subdirectory(Optimise)
add_subdirectory(Geometry)
add_subdirectory(Math)
add_subdirectory(LeastSquares)
add_subdirectory(Estimation)
add_subdirectory(Image)
add_subdirectory(ImageIO)
add_subdirectory(3D)
if(OpenCV_FOUND)
    add_subdirectory(OpenCV)
endif()
add_subdirectory(Video)

# Optional GoPro GPMF metadata support
if(WITH_GPMF AND HAVE_GPMF)
    add_subdirectory(GoPro)
endif()

# Optional Debug Display stack (its bgfx dependency isn't fetched with RAVL2_MIN_DEPS)
if(RAVL2_ENABLE_DISPLAY_STACK AND NOT RAVL2_MIN_DEPS)
    add_subdirectory(Display)
endif()

# If OpenGL is found, add the OpenGL subdirectory
if(TARGET OpenGL::GL)
    add_subdirectory(OpenGL)
endif()

# If dlib is found, add the dlib subdirectory
if(TARGET dlib::dlib AND NOT RAVL2_MIN_DEPS)
    add_subdirectory(Dlib)
endif()

if(TARGET Qt${QT_VERSION_MAJOR}::Core AND NOT RAVL2_MIN_DEPS)
    add_subdirectory(Qt)
endif()

# Intel RealSense depth cameras, through librealsense2 when it's installed.
option(RAVL2_WITH_REALSENSE "Build RealSense support if librealsense2 is found" ON)
if(RAVL2_WITH_REALSENSE AND NOT RAVL2_MIN_DEPS)
    # The usual places first (or -Drealsense2_DIR=...), then ROS installs, which often provide the only copy
    # (e.g. /opt/ros/jazzy/lib/x86_64-linux-gnu/cmake/realsense2).
    find_package(realsense2 CONFIG QUIET)
    if(NOT realsense2_FOUND)
        file(GLOB RAVL2_REALSENSE_ROS_DIRS LIST_DIRECTORIES true
             "/opt/ros/*/lib/${CMAKE_LIBRARY_ARCHITECTURE}/cmake/realsense2"
             "/opt/ros/*/lib/cmake/realsense2"
             "/opt/ros/*/share/realsense2/cmake")
        if(RAVL2_REALSENSE_ROS_DIRS)
            find_package(realsense2 CONFIG QUIET PATHS ${RAVL2_REALSENSE_ROS_DIRS} NO_DEFAULT_PATH)
        endif()
    endif()
    if(TARGET realsense2::realsense2)
        message(STATUS "RealSense: using librealsense2 ${realsense2_VERSION} from ${realsense2_DIR}")
        add_subdirectory(RealSense)
    else()
        message(STATUS "RealSense: librealsense2 not found (searched CMAKE_PREFIX_PATH, the system paths and "
                       "/opt/ros/*/lib/...cmake/realsense2); building without RealSense support. "
                       "Point at an install with -Drealsense2_DIR=<dir containing realsense2Config.cmake>.")
    endif()
endif()

include(GenerateExportHeader)

add_library(Ravl2Core
    Index.cc Index.hh
    Angle.hh Angle.cc
    Array1.cc Array1.hh
    Array.cc Array.hh
    ArrayIterZip.cc ArrayIterZip.hh
    ScanWindow.cc ScanWindow.hh
    Assert.hh
    IndexRangeSet.cc IndexRangeSet.hh
    Sentinel.cc Sentinel.hh
    Types.cc Types.hh
    Resource.cc Resource.hh
    LoopIter.cc LoopIter.hh
    IndexRange1.cc IndexRange1.hh
    IndexRange.cc IndexRange.hh
    Concepts.hh
    CallbackArray.cc CallbackArray.hh
    StringUtils.cc StringUtils.hh
    Base64.cc Base64.hh
    Configuration.cc Configuration.hh
    ConfigJson.cc ConfigJson.hh
    Pixel/Pixel.cc Pixel/Pixel.hh
    Pixel/Colour.cc Pixel/Colour.hh
    Pixel/PixelPlane.cc Pixel/PixelPlane.hh
    IO/InputSequence.cc IO/InputSequence.hh
    IO/OutputFormat.cc IO/OutputFormat.hh
    IO/TypeConverter.cc IO/TypeConverter.hh
    IO/Load.cc IO/Load.hh
    IO/NumberedFiles.cc IO/NumberedFiles.hh
    IO/Save.cc IO/Save.hh
    IO/Url.cc IO/Url.hh
    IO/InputFormat.cc IO/InputFormat.hh
    IO/Cereal.cc IO/Cereal.hh
    IO/StreamPosition.hh
    IO/Attributes.hh IO/Attributes.cc
    IO/StreamInput.hh IO/StreamInput.cc
    IO/StreamOutput.cc IO/StreamOutput.hh
    IO/InputStreamContainer.cc IO/InputStreamContainer.hh
    IO/OutputSequence.hh IO/OutputSequence.cc
    ThreadedQueue.cc ThreadedQueue.hh
    Threads.cc Threads.hh
    Numerics.cc Numerics.hh
    Eigen.cc Eigen.hh
    SpatialHash.cc SpatialHash.hh
    DistanceTransform.cc DistanceTransform.hh
    Catch2checks.hh
    Logging.cc Logging.hh
    EntryPnt.cc EntryPnt.hh
)

add_library(ravl2::Ravl2Core ALIAS Ravl2Core)

target_link_libraries(Ravl2Core PRIVATE RAVL2_options RAVL2_warnings)

# We need to define CEREAL_THREAD_SAFE 1 for cereal to be thread safe
target_compile_definitions(Ravl2Core PUBLIC CEREAL_THREAD_SAFE=1)

# fmt/spdlog must come first: header-only packages from a system prefix (e.g. Homebrew
# cereal/Eigen) export that prefix's include dir (/opt/homebrew/include), which would
# otherwise shadow the pinned CPM fmt headers with a system fmt of a different version.
target_link_libraries(Ravl2Core PUBLIC fmt::fmt spdlog::spdlog Eigen3::Eigen cereal::cereal nlohmann_json::nlohmann_json)

target_include_directories(Ravl2Core ${WARNING_GUARD} PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/src>
        $<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/include>)

message(STATUS "RAVL2 Binary     : ${PROJECT_BINARY_DIR}")
message(STATUS "RAVL2 Installing : ${CMAKE_INSTALL_PREFIX}")
message(STATUS "RAVL2 Source     : ${PROJECT_SOURCE_DIR}")

target_compile_definitions(Ravl2Core PRIVATE -DRAVL_SOURCE_DIR="${PROJECT_SOURCE_DIR}" -DRAVL_BINARY_DIR="${PROJECT_BINARY_DIR}" -DRAVL_INSTALL_PREFIX="${CMAKE_INSTALL_PREFIX}")


target_compile_features(Ravl2Core PUBLIC cxx_std_23)

set_target_properties(
        Ravl2Core
        PROPERTIES VERSION ${PROJECT_VERSION}
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN YES)

generate_export_header(Ravl2Core EXPORT_FILE_NAME ${PROJECT_BINARY_DIR}/include/ravl2/Ravl2Core_export.hpp)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(Ravl2Core PUBLIC SAMPLE_LIBRARY_STATIC_DEFINE)
endif()
