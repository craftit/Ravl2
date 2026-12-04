find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets)

# Enable automatic handling of Qt UI files
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)

# Add the executable
add_executable(SimplePlayer
    main.cpp
    MainWindow.cpp
    MainWindow.h
    VideoPlayer.cpp
    VideoPlayer.h
)

# Link Qt and Ravl2 libraries
target_link_libraries(SimplePlayer PRIVATE
    Qt${QT_VERSION_MAJOR}::Widgets
    Ravl2Video
    Ravl2Qt
)

target_compile_features(SimplePlayer PRIVATE cxx_std_23)
target_compile_definitions(SimplePlayer PRIVATE RAVL_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# Set installation target
install(TARGETS SimplePlayer
    RUNTIME DESTINATION bin
    BUNDLE DESTINATION bin
)
