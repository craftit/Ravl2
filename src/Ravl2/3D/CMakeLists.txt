
include(GenerateExportHeader)

add_library (Ravl2x3D
  PinholeCamera.cc PinholeCamera.hh
  PinholeCamera0.cc PinholeCamera0.hh
  PinholeCamera1.cc PinholeCamera1.hh
  PinholeCamera2.cc PinholeCamera2.hh
  PinholeCamera3.cc PinholeCamera3.hh
  PinholeCamera4.cc PinholeCamera4.hh
  PinholeCameraFisheye.cc PinholeCameraFisheye.hh
  PinholeCameraArray.cc PinholeCameraArray.hh
  Vertex.cc Vertex.hh
  Tri.cc Tri.hh
  TriMesh.cc TriMesh.hh
  TexTriMesh.cc TexTriMesh.hh
  MeshShapes.cc MeshShapes.hh
  MeshIO.cc MeshIO.hh
  VoxelGrid.cc VoxelGrid.hh
  VoxelRayIter.cc VoxelRayIter.hh
  VoxeliseMesh.cc VoxeliseMesh.hh
  Triangulate.cc Triangulate.hh
  MarchingCubes.cc MarchingCubes.hh
  DepthFusion.cc DepthFusion.hh
  Rasterise.cc Rasterise.hh
)

add_library(ravl2::Ravl2x3D ALIAS Ravl2x3D)

# Depth fusion gives the same bytes on every machine: no fused multiply-adds (Apple clang on arm64, and GCC or
# clang where the target has FMA, would otherwise fuse a*b+c, rounding once where other machines round twice).
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  set_source_files_properties(DepthFusion.cc PROPERTIES COMPILE_OPTIONS -ffp-contract=off)
endif()

target_link_libraries(Ravl2x3D PRIVATE RAVL2_options RAVL2_warnings)
target_link_libraries(Ravl2x3D PUBLIC Ravl2Core Ravl2Geometry)

target_include_directories(Ravl2x3D ${WARNING_GUARD} PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/src>
        $<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/include>)

target_compile_features(Ravl2x3D PUBLIC cxx_std_23)

set_target_properties(
        Ravl2x3D
        PROPERTIES VERSION ${PROJECT_VERSION}
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN YES)

generate_export_header(Ravl2x3D EXPORT_FILE_NAME ${PROJECT_BINARY_DIR}/include/ravl2/Ravl2Core_export.hpp)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(Ravl2x3D PUBLIC SAMPLE_LIBRARY_STATIC_DEFINE)
endif()



# doVolume: signed distance volumes a step at a time (fuse, distance, combine, smooth, mesh, slice).
add_executable(doVolume doVolume.cc)
target_link_libraries(doVolume PRIVATE RAVL2_options RAVL2_warnings Ravl2x3D Ravl2ImageIO CLI11::CLI11)
