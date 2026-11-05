cmake_minimum_required(VERSION 3.20)
project(smarthall VERSION 3.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O2")

# ── build options ────────────────────────────────────────────────────────────
#   SMARTHALL_WITH_DXRT         DeepX DX-M1 NPU face engine (production)          AUTO = when DXRT is installed
#   SMARTHALL_WITH_ONNXRUNTIME  CPU face engine (fallback for PCs without the NPU) AUTO = when ONNX Runtime is found
set(SMARTHALL_WITH_DXRT "AUTO" CACHE STRING "DeepX NPU face engine: ON | OFF | AUTO")
set(SMARTHALL_WITH_ONNXRUNTIME "AUTO" CACHE STRING "ONNX Runtime CPU face engine: ON | OFF | AUTO")
set_property(CACHE SMARTHALL_WITH_DXRT PROPERTY STRINGS ON OFF AUTO)
set_property(CACHE SMARTHALL_WITH_ONNXRUNTIME PROPERTY STRINGS ON OFF AUTO)
option(SMARTHALL_BUILD_TESTS "Build the C++ unit tests (ctest)" ON)

# ── where the dependencies come from ─────────────────────────────────────────
# DeepX host / Docker image:  apt install libopencv-dev libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev
#                             libssl-dev + DXRT in /usr/local (its libonnxruntime is reused for the CPU engine)
# Developer box without root: scripts/bootstrap_deps.sh fills backend/.deps and this file picks it up.
set(DEPS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.deps" CACHE PATH "Locally bootstrapped dependencies")
set(THIRD_PARTY "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
set(SYSLIB "/usr/lib/${CMAKE_LIBRARY_ARCHITECTURE}")
if(NOT CMAKE_LIBRARY_ARCHITECTURE)
  set(SYSLIB "/usr/lib/x86_64-linux-gnu")
endif()

# OpenCV (core, imgproc, imgcodecs; videoio enables the FFmpeg last-resort camera decoder)
if(EXISTS "${DEPS_DIR}/opencv/lib/cmake/opencv4")
  set(OpenCV_DIR "${DEPS_DIR}/opencv/lib/cmake/opencv4")
endif()
find_package(OpenCV REQUIRED COMPONENTS core imgproc imgcodecs OPTIONAL_COMPONENTS videoio)
set(SMARTHALL_WITH_VIDEOIO 0)
if(OpenCV_videoio_FOUND OR "opencv_videoio" IN_LIST OpenCV_LIBS)
  set(SMARTHALL_WITH_VIDEOIO 1)
endif()

# OpenSSL (libcrypto: scrypt / pbkdf2 / sha / hmac / random)
find_package(OpenSSL QUIET COMPONENTS Crypto)
if(NOT OpenSSL_FOUND)
  add_library(OpenSSL::Crypto UNKNOWN IMPORTED)
  set_target_properties(OpenSSL::Crypto PROPERTIES IMPORTED_LOCATION "${SYSLIB}/libcrypto.so.3"
    INTERFACE_INCLUDE_DIRECTORIES "${DEPS_DIR}/sysroot/usr/include;${DEPS_DIR}/sysroot/usr/include/x86_64-linux-gnu")
endif()

# GStreamer (camera pipeline: app sink/src, video frames)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(GST QUIET IMPORTED_TARGET gstreamer-1.0 gstreamer-app-1.0 gstreamer-video-1.0)
endif()
add_library(gst_deps INTERFACE)
if(GST_FOUND)
  target_link_libraries(gst_deps INTERFACE PkgConfig::GST)
else()
  set(SR "${DEPS_DIR}/sysroot/usr")
  target_include_directories(gst_deps SYSTEM INTERFACE "${SR}/include/gstreamer-1.0" "${SR}/include/glib-2.0"
    "${SR}/lib/x86_64-linux-gnu/glib-2.0/include")
  target_link_libraries(gst_deps INTERFACE "${SYSLIB}/libgstvideo-1.0.so.0" "${SYSLIB}/libgstapp-1.0.so.0"
    "${SYSLIB}/libgstbase-1.0.so.0" "${SYSLIB}/libgstreamer-1.0.so.0" "${SYSLIB}/libgobject-2.0.so.0" "${SYSLIB}/libglib-2.0.so.0")
endif()

# DeepX runtime: /usr/local/lib/cmake/dxrt (libdxrt-bin package or a dx_rt source install)
set(HAVE_DXRT OFF)
if(NOT SMARTHALL_WITH_DXRT STREQUAL "OFF")
  find_package(dxrt QUIET)
  if(dxrt_FOUND AND NOT TARGET dxrt::dxrt)
    # DXRT >= 3.4 exports dxrt::dxrt; DXRT <= 3.3 (dx_rt source install) only sets DXRT_LIBRARY
    find_path(DXRT_INCLUDE_DIR NAMES dxrt/dxrt_api.h HINTS /usr/local/include)
    if(NOT DXRT_LIBRARY)
      find_library(DXRT_LIBRARY NAMES dxrt HINTS /usr/local/lib)
    endif()
    if(DXRT_LIBRARY AND DXRT_INCLUDE_DIR)
      add_library(dxrt::dxrt UNKNOWN IMPORTED)
      set_target_properties(dxrt::dxrt PROPERTIES IMPORTED_LOCATION "${DXRT_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${DXRT_INCLUDE_DIR}")
    endif()
  endif()
  if(TARGET dxrt::dxrt)
    set(HAVE_DXRT ON)
  elseif(SMARTHALL_WITH_DXRT STREQUAL "ON")
    message(FATAL_ERROR "SMARTHALL_WITH_DXRT=ON but DXRT was not found (install dx_rt, or docker/prepare_vendor.sh for images)")
  endif()
endif()

# ONNX Runtime: the one DXRT already loads (same version in the process), else ONNXRUNTIME_ROOT / backend/.deps
set(HAVE_ORT OFF)
if(NOT SMARTHALL_WITH_ONNXRUNTIME STREQUAL "OFF")
  set(ONNXRUNTIME_ROOT "" CACHE PATH "ONNX Runtime install (include/, lib/)")
  set(_ort_hints ${ONNXRUNTIME_ROOT})
  if(HAVE_DXRT)
    list(PREPEND _ort_hints /usr/local)
  endif()
  list(APPEND _ort_hints "${DEPS_DIR}/onnxruntime" /usr/local /usr)
  find_path(ORT_INCLUDE_DIR NAMES onnxruntime_cxx_api.h HINTS ${_ort_hints} PATH_SUFFIXES include include/onnxruntime NO_DEFAULT_PATH)
  find_library(ORT_LIBRARY NAMES onnxruntime HINTS ${_ort_hints} PATH_SUFFIXES lib lib64 NO_DEFAULT_PATH)
  if(ORT_INCLUDE_DIR AND ORT_LIBRARY)
    set(HAVE_ORT ON)
    add_library(onnxruntime SHARED IMPORTED)
    set_target_properties(onnxruntime PROPERTIES IMPORTED_LOCATION "${ORT_LIBRARY}" INTERFACE_INCLUDE_DIRECTORIES "${ORT_INCLUDE_DIR}")
    get_filename_component(ORT_LIBDIR "${ORT_LIBRARY}" DIRECTORY)
  elseif(SMARTHALL_WITH_ONNXRUNTIME STREQUAL "ON")
    message(FATAL_ERROR "SMARTHALL_WITH_ONNXRUNTIME=ON but ONNX Runtime was not found (set ONNXRUNTIME_ROOT)")
  endif()
endif()
if(NOT HAVE_DXRT AND NOT HAVE_ORT)
  message(WARNING "Neither DXRT nor ONNX Runtime found: the server builds, but cameras cannot recognise faces")
endif()
message(STATUS "Smart Hall ${PROJECT_VERSION}: NPU engine=${HAVE_DXRT}  CPU engine=${HAVE_ORT}  FFmpeg fallback=${SMARTHALL_WITH_VIDEOIO}")

# SQLite (amalgamation, compiled in)
add_library(sqlite3 STATIC "${THIRD_PARTY}/sqlite/sqlite3.c")
target_include_directories(sqlite3 PUBLIC "${THIRD_PARTY}/sqlite")
target_compile_definitions(sqlite3 PRIVATE SQLITE_THREADSAFE=1 SQLITE_DEFAULT_WAL_SYNCHRONOUS=1 SQLITE_OMIT_LOAD_EXTENSION)
set_target_properties(sqlite3 PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ── vision: face engines, camera capture, tracking (no web code) ─────────────
set(VISION_SOURCES
  src/vision/common.cpp
  src/vision/face_align.cpp
  src/vision/face_backend.cpp
  src/vision/byte_tracker.cpp
  src/vision/rtsp_capture.cpp)
if(HAVE_DXRT)
  list(APPEND VISION_SOURCES src/vision/npu/npu_face_engine.cpp src/vision/npu/scrfd_factories.cpp)
endif()
if(HAVE_ORT)
  list(APPEND VISION_SOURCES src/vision/cpu/onnx_face_engine.cpp)
endif()
add_library(smarthall_vision STATIC ${VISION_SOURCES})
target_include_directories(smarthall_vision PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(smarthall_vision PUBLIC ${OpenCV_LIBS} gst_deps pthread)
target_compile_definitions(smarthall_vision PUBLIC
  SMARTHALL_WITH_DXRT=$<BOOL:${HAVE_DXRT}> SMARTHALL_WITH_ONNXRUNTIME=$<BOOL:${HAVE_ORT}>
  PRIVATE SMARTHALL_WITH_VIDEOIO=${SMARTHALL_WITH_VIDEOIO})
target_compile_options(smarthall_vision PRIVATE -Wall -Wextra -Wno-unused-parameter)
if(HAVE_DXRT)
  # vendored dx_app pre/post-processing headers (DEEPX licence, see third_party/dxapp/VENDORED.md)
  target_include_directories(smarthall_vision SYSTEM PRIVATE "${THIRD_PARTY}/dxapp")
  target_link_libraries(smarthall_vision PUBLIC dxrt::dxrt)
endif()
if(HAVE_ORT)
  target_link_libraries(smarthall_vision PUBLIC onnxruntime)
endif()

# ── the application ──────────────────────────────────────────────────────────
file(GLOB_RECURSE APP_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
list(FILTER APP_SOURCES EXCLUDE REGEX "/src/vision/")
add_executable(smarthall ${APP_SOURCES})
target_include_directories(smarthall PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(smarthall SYSTEM PRIVATE "${THIRD_PARTY}/httplib" "${THIRD_PARTY}/json" "${THIRD_PARTY}/stb")
target_compile_definitions(smarthall PRIVATE CPPHTTPLIB_THREAD_POOL_COUNT=64 SMARTHALL_VERSION="${PROJECT_VERSION}")
target_compile_options(smarthall PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(smarthall PRIVATE smarthall_vision sqlite3 OpenSSL::Crypto ${OpenCV_LIBS} gst_deps pthread dl)
if(HAVE_ORT)
  set_target_properties(smarthall PROPERTIES BUILD_RPATH "${ORT_LIBDIR}" INSTALL_RPATH "$ORIGIN/../lib;${ORT_LIBDIR}")
endif()

install(TARGETS smarthall RUNTIME DESTINATION bin)

# ── unit tests (no camera, no NPU needed) ────────────────────────────────────
if(SMARTHALL_BUILD_TESTS)
  enable_testing()
  add_executable(vision_tests tests/cpp/vision_tests.cpp)
  target_link_libraries(vision_tests PRIVATE smarthall_vision)
  add_test(NAME vision_tests COMMAND vision_tests)
endif()
