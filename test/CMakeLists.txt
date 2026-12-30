cmake_minimum_required(VERSION 3.15...3.23)

project(CmakeConfigPackageTests LANGUAGES CXX)

# ---- Test as standalone project the exported config package ----

if(PROJECT_IS_TOP_LEVEL OR TEST_INSTALLED_VERSION)
  enable_testing()

  find_package(ravl2 CONFIG REQUIRED) # for intro, project_options, ...

  if(NOT TARGET RAVL2_options)
    message(FATAL_ERROR "Required config package not found!")
    return() # be strictly paranoid for Template Janitor github action! CK
  endif()
endif()

# ---- Dependencies ----
# The following prevents the tests from being deleted if test discovery fails
#set(CMAKE_CATCH_DISCOVER_TESTS_DISCOVERY_MODE PRE_TEST)

find_package(Catch2 3 REQUIRED)

# If we're using fetchContent, we need to add the Catch2 extra directory to the module path
list(APPEND CMAKE_MODULE_PATH ${Catch2_SOURCE_DIR}/extras)
# The following is needed on ubuntu 24.04
list(APPEND CMAKE_MODULE_PATH ${Catch2_DIR})

include(CTest)
include(Catch)

if(PROJECT_IS_TOP_LEVEL OR TEST_INSTALLED_VERSION)
  # Provide a simple smoke test to make sure that the CLI works and can display a --help message
  add_test(NAME cli.has_help COMMAND intro --help)

  # Provide a test to verify that the version being reported from the application
  # matches the version given to CMake. This will be important once you package
  # your program. Real world shows that this is the kind of simple mistake that is easy
  # to make, but also easy to test for.
  add_test(NAME cli.version_matches COMMAND intro --version)
  set_tests_properties(cli.version_matches PROPERTIES PASS_REGULAR_EXPRESSION "${PROJECT_VERSION}")
endif ()

add_executable(test_call test_calls.cc)
target_link_libraries(test_call PRIVATE ravl2::RAVL2_warnings ravl2::RAVL2_options ravl2::Ravl2Core Catch2::Catch2WithMain)


add_executable(tests
        test_index.cc
        test_core.cc
        test_math.cc
        test_geometry.cc
        test_polygon.cc
        test_image.cc
        test_harrisAffine.cc
        test_draw.cc
        test_offset_origins.cc
        test_boundary.cc
        test_segmentation.cc
        test_pixel.cc
        test_lines.cc
        test_edgeDetector.cc
        test_ppht.cc
        test_chartDetector.cc
        test_morphology.cc
        test_distanceTransform.cc
        test_remap.cc
        test_rasterise.cc
        test_CallbackArray.cc
        test_base64.cc
        test_configuration.cc
        test_quaternion.cc
        test_RankedScoreArray.cc
        test_3d.cc
        test_mesh.cc
        test_volume.cc
        test_voxels.cc
        test_threads.cc
        test_Similarity.cc
        test_io.cc
        test_ThreadedQueue.cc
        test_warpScale.cc
        test_optimise.cc
        test_patchCorrelation.cc
        test_projective.cc
        test_eigen.cc
        test_planes.cc
        test_pixelplane.cc
        test_PlanarImage.cc
        test_spatialhash.cc
        test_BayesianOptimise.cc
        test_RandomSearchOptimise.cc
        test_ParticleSwarmOptimise.cc
        test_CmaesOptimise.cc
        test_OptimiseBobyqa.cc
        test_MemoryMediaContainer.cc
        test_VideoFrame.cc
        test_VideoIO.cc
        test_VideoWriter.cc
        test_imageio_jpeg.cc
        test_imageio_jpeg_save.cc
        test_imageio_jpeg_planar.cc
        test_imageio_png.cc
        test_types_duration.cc
        test_types.cc
        test_array_ranges.cc
        test_gps.cc
        test_instantiation.cc
        test_capture.cc
        test_network_stream.cc
        test_attributes.cc
        test_pixel_convention.cc
        test_vectordocument.cc
        test_LeastSquares.cc
        test_SparseLM.cc
        test_LeastSquaresBounds.cc
        test_KalmanFilter.cc
        test_TwoViewCalibration.cc
        test_PoseFromPoints.cc
        test_ManyViewStart.cc
        test_RotationAveraging.cc
)
target_compile_definitions(tests PRIVATE -DRAVL_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(
  tests
  PRIVATE ravl2::RAVL2_warnings
          ravl2::RAVL2_options
          ravl2::Ravl2Core
          ravl2::Ravl2Geometry
          ravl2::Ravl2Math
          ravl2::Ravl2Image
          ravl2::Ravl2ImageSegmentation
          ravl2::Ravl2x3D
          ravl2::Ravl2ImageIO
          ravl2::Ravl2Video
          ravl2::Ravl2Optimise
          ravl2::Ravl2LeastSquares
          ravl2::Ravl2Estimation
          Catch2::Catch2WithMain
          Eigen3::Eigen)
# The Display stack is optional (RAVL2_ENABLE_DISPLAY_STACK).
if(TARGET ravl2::Ravl2Display)
  target_sources(tests PRIVATE Display_Normalization_tests.cc Display_3D_E2E_tests.cc Display_Commands_tests.cc Display_Timeline_tests.cc)
  target_link_libraries(tests PRIVATE ravl2::Ravl2Display)
  # The 3D view's input through the real channel windows, under a bare ImGui context and bgfx's Noop renderer. The
  # libraries are static, so the tests share Ravl2Display's ImGui and bgfx.
  if(TARGET imgui AND TARGET bgfx)
    target_sources(tests PRIVATE Display_Input3D_tests.cc)
    target_link_libraries(tests PRIVATE imgui bgfx)
  endif()
  # The Timeline window's mouse and keys, under a bare ImGui and ImPlot context.
  if(TARGET imgui AND TARGET implot)
    target_sources(tests PRIVATE Display_TimelineUi_tests.cc Display_Overlays_tests.cc)
    target_link_libraries(tests PRIVATE imgui implot)
  endif()
endif()
# Only test_segmentation's DODEBUG path uses the OpenCV bridge.
if(TARGET ravl2::Ravl2Qt)
  target_sources(tests PRIVATE test_qt.cc)
  target_link_libraries(tests PRIVATE ravl2::Ravl2Qt)
endif()
if(TARGET ravl2::Ravl2RealSense)
  target_sources(tests PRIVATE test_realsense.cc)
  target_link_libraries(tests PRIVATE ravl2::Ravl2RealSense)
endif()
if(TARGET Ravl2OpenGL)
  target_sources(tests PRIVATE test_opengl.cc)
  target_link_libraries(tests PRIVATE Ravl2OpenGL)
endif()
if(TARGET ravl2::Ravl2OpenCV)
  target_sources(tests PRIVATE test_opencv.cc)
  target_link_libraries(tests PRIVATE ravl2::Ravl2OpenCV)
endif()

# The GoPro module is optional -- GoPro/CMakeLists.txt returns early without a GPMF parser, so the
# target may not exist. Add its tests only when it does.
if(TARGET Ravl2GoPro)
  target_sources(tests PRIVATE test_videoGpsSampler.cc)
  target_link_libraries(tests PRIVATE ravl2::Ravl2GoPro)
endif()

if(WIN32 AND BUILD_SHARED_LIBS)
  add_custom_command(
    TARGET tests
    PRE_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_RUNTIME_DLLS:tests> $<TARGET_FILE_DIR:tests>
    COMMAND_EXPAND_LISTS)
endif()

# automatically discover tests that are defined in catch based test files you can modify the unittests. Set TEST_PREFIX
# to whatever you want, or use different for different binaries
catch_discover_tests(
  tests
  TEST_PREFIX
  "ravl2_unittests."
  REPORTER
  XML
  OUTPUT_DIR
  .
  OUTPUT_PREFIX
  "ravl2_unittests."
  OUTPUT_SUFFIX
  .xml
  # Catch2 exits with 4 when everything it ran was skipped (e.g. no camera for the capture test): report that
  # as skipped, not failed. Catch2 3.4 otherwise exits with the number of failed assertions, so a test with exactly 4 was
  # reported as skipped too: stop at 3. (One argument: Catch2 3.16's CMake script
  # joins several into one with ";".)
  EXTRA_ARGS
  --abortx=3
  # Sanitizer builds: ignore leaks inside NVIDIA's driver (see lsan.supp). Harmless in other builds.
  PROPERTIES
  SKIP_RETURN_CODE
  4
  ENVIRONMENT
  "LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/lsan.supp")

# Optimisers created only by name: a program that references no optimiser class must still find them all after
# initOptimise() (static builds drop unreferenced files, and their factory registrations with them).
add_executable(static_registration test_static_registration.cc)
target_link_libraries(static_registration PRIVATE ravl2::RAVL2_warnings ravl2::RAVL2_options ravl2::Ravl2Optimise)
add_test(NAME ravl2.static_registration COMMAND static_registration)

# The AVX2 dense Cholesky (Fast numerics) shares no code with the rest of the library.
if(TARGET Ravl2DenseCholeskyFast AND CMAKE_NM)
  add_test(NAME ravl2.fast_cholesky_symbols
           COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM} "-DOBJECTS=$<TARGET_OBJECTS:Ravl2DenseCholeskyFast>"
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckFastSymbols.cmake)
endif()

# Add a file containing a set of constexpr tests
add_executable(constexpr_tests constexpr_tests.cpp)
target_link_libraries(
  constexpr_tests
  PRIVATE ravl2::RAVL2_warnings
          ravl2::RAVL2_options
          ravl2::Ravl2Core
          Catch2::Catch2WithMain)

catch_discover_tests(
  constexpr_tests
  TEST_PREFIX
  "ravl2_constexpr."
  REPORTER
  XML
  OUTPUT_DIR
  .
  OUTPUT_PREFIX
  "ravl2_constexpr."
  OUTPUT_SUFFIX
  .xml)

# Disable the constexpr portion of the test, and build again this allows us to have an executable that we can debug when
# things go wrong with the constexpr testing
add_executable(relaxed_constexpr_tests constexpr_tests.cpp)
target_link_libraries(
  relaxed_constexpr_tests
  PRIVATE ravl2::RAVL2_warnings
          ravl2::RAVL2_options
          ravl2::Ravl2Core
          Catch2::Catch2WithMain)
target_compile_definitions(relaxed_constexpr_tests PRIVATE -DCATCH_CONFIG_RUNTIME_STATIC_REQUIRE)

catch_discover_tests(
  relaxed_constexpr_tests
  TEST_PREFIX
  "ravl2_relaxed_constexpr."
  REPORTER
  XML
  OUTPUT_DIR
  .
  OUTPUT_PREFIX
  "ravl2_relaxed_constexpr."
  OUTPUT_SUFFIX
  .xml)
