
add_executable(benchmarkAccess benchmarkAccess.cc)
target_link_libraries (benchmarkAccess PUBLIC Ravl2Core )

add_executable(exAssert exAssert.cc)
target_link_libraries (exAssert PUBLIC Ravl2Core )

if(TARGET Ravl2OpenCV)
    add_executable(exCorner exCorner.cc)
    target_link_libraries (exCorner PUBLIC Ravl2Image Ravl2OpenCV CLI11::CLI11)

    add_executable(exHarrisAffine exHarrisAffine.cc)
    target_link_libraries (exHarrisAffine PUBLIC Ravl2Image Ravl2OpenCV CLI11::CLI11)

    add_executable(exPPHT exPPHT.cc)
    target_link_libraries (exPPHT PUBLIC Ravl2Image Ravl2OpenCV CLI11::CLI11)

    add_executable(extrema extrema.cc)
    target_link_libraries (extrema PUBLIC Ravl2Image Ravl2ImageSegmentation Ravl2OpenCV CLI11::CLI11)

    # Undistortion and signed distances against OpenCV's; results in src/Ravl2/Image/ReadMe.md.
    add_executable(benchmarkOpenCV benchmarkOpenCV.cc)
    target_link_libraries (benchmarkOpenCV PRIVATE Ravl2Image Ravl2x3D Ravl2OpenCV CLI11::CLI11 fmt::fmt)
endif()

# Least squares: fitting with solveLM, and bundle adjustment with SparseLM
add_executable(exFitPose exFitPose.cc)
target_link_libraries(exFitPose PRIVATE Ravl2LeastSquares Ravl2x3D fmt::fmt)

add_executable(exBundleAdjust exBundleAdjust.cc)
target_link_libraries(exBundleAdjust PRIVATE Ravl2LeastSquares Ravl2x3D CLI11::CLI11 fmt::fmt)

add_executable(exRobustFit exRobustFit.cc)
target_link_libraries(exRobustFit PRIVATE Ravl2LeastSquares fmt::fmt)

add_executable(exTwoView exTwoView.cc)
target_link_libraries(exTwoView PRIVATE Ravl2LeastSquares Ravl2x3D fmt::fmt)

add_executable(exCalibrate exCalibrate.cc)
target_link_libraries(exCalibrate PRIVATE Ravl2LeastSquares Ravl2x3D fmt::fmt)

add_executable(exFitServo exFitServo.cc)
target_link_libraries(exFitServo PRIVATE Ravl2LeastSquares fmt::fmt)

add_executable(exMeshOffsets exMeshOffsets.cc)
target_link_libraries(exMeshOffsets PRIVATE Ravl2LeastSquares CLI11::CLI11 fmt::fmt)

# SparseLM against Ceres on the same problems, where Ceres is installed (not a dependency of the library).
find_package(Ceres QUIET)
if(Ceres_FOUND)
  add_executable(benchmarkCeres benchmarkCeres.cc)
  target_include_directories(benchmarkCeres PRIVATE ${PROJECT_SOURCE_DIR}/test)
  target_link_libraries(benchmarkCeres PRIVATE Ravl2LeastSquares Ravl2x3D Ceres::ceres CLI11::CLI11 fmt::fmt)
endif()

add_executable(exRandomSearchOptimise exRandomSearchOptimise.cc)
target_link_libraries (exRandomSearchOptimise PUBLIC Ravl2Optimise CLI11::CLI11)

# Examples that show video through the optional Display stack (RAVL2_ENABLE_DISPLAY_STACK)
if(TARGET Ravl2Display)
    # Create the exMediaContainer example
    add_executable(exMediaContainer exMediaContainer.cc )
    target_compile_definitions(exMediaContainer PUBLIC -DRAVL_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
    target_link_libraries(exMediaContainer PRIVATE Ravl2Video Ravl2Display CLI11::CLI11)

    # Create the exWebcamCapture example
    add_executable(exWebcamCapture exWebcamCapture.cc)
    target_link_libraries(exWebcamCapture PRIVATE Ravl2Video Ravl2Display CLI11::CLI11 )

    # Show a volume a slice at a time
    add_executable(exVolumeView exVolumeView.cc)
    target_link_libraries(exVolumeView PRIVATE Ravl2x3D Ravl2Display CLI11::CLI11)
endif()

# List and set a camera's controls (V4L2) without streaming from it
add_executable(cameraControls cameraControls.cc)
target_link_libraries(cameraControls PRIVATE Ravl2Video CLI11::CLI11)
if(TARGET Ravl2RealSense)
    target_link_libraries(cameraControls PRIVATE Ravl2RealSense)
    target_compile_definitions(cameraControls PRIVATE RAVL2_HAVE_REALSENSE=1)
else()
    target_compile_definitions(cameraControls PRIVATE RAVL2_HAVE_REALSENSE=0)
endif()

# Create the exGoProMetadata example (conditional on GPMF support)
if(WITH_GPMF AND HAVE_GPMF)
    add_executable(exGoProMetadata exGoProMetadata.cc)
    target_link_libraries(exGoProMetadata PRIVATE Ravl2Video Ravl2GoPro CLI11::CLI11)
    target_compile_definitions(exGoProMetadata PRIVATE WITH_GPMF=1)
endif()

find_package(CLI11 CONFIG REQUIRED)

if(TARGET Ravl2Video)
    add_executable(benchmarkExtrema benchmarkExtrema.cc)
    target_compile_definitions(benchmarkExtrema PRIVATE -DRAVL_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
    target_link_libraries(benchmarkExtrema PRIVATE Ravl2ImageSegmentation Ravl2Video CLI11::CLI11)
endif()

add_executable(intro intro.cc)
target_link_libraries (intro PUBLIC Ravl2Core CLI11::CLI11)

if(TARGET Ravl2Qt)
    add_subdirectory(SimplePlayer)
endif()