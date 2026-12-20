# Ninja + clang-cl toolchain for the Wind LLVM 18 out-of-tree target.
# No Visual Studio generator and no vcvars environment is required;
# MSVC headers/libraries and the Windows SDK are passed explicitly.
#
# Required cache variables (or environment fallbacks):
#   WIND_LLVM_ROOT            LLVM 18 installation root (env: LLVM_HOME / LLVM_ROOT)
#   WIND_MSVC_DIR             MSVC toolchain root (env: VCToolsInstallDir)
#   WIND_WINDOWS_SDK_DIR      Windows SDK root (env: WindowsSdkDir)
#   WIND_WINDOWS_SDK_VERSION  Windows SDK version (env: WindowsSDKVersion)

set(CMAKE_SYSTEM_NAME Windows)

set(WIND_LLVM_ROOT "" CACHE PATH "LLVM 18 installation root")
set(WIND_MSVC_DIR "" CACHE PATH "MSVC toolchain root")
set(WIND_WINDOWS_SDK_DIR "" CACHE PATH "Windows SDK root")
set(WIND_WINDOWS_SDK_VERSION "" CACHE STRING "Windows SDK version")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES
  WIND_LLVM_ROOT WIND_MSVC_DIR WIND_WINDOWS_SDK_DIR WIND_WINDOWS_SDK_VERSION)

if(NOT WIND_LLVM_ROOT)
  if(DEFINED ENV{LLVM_HOME})
    file(TO_CMAKE_PATH "$ENV{LLVM_HOME}" _wind_llvm_root)
    string(REGEX REPLACE "/$" "" _wind_llvm_root "${_wind_llvm_root}")
    set(WIND_LLVM_ROOT "${_wind_llvm_root}" CACHE PATH "LLVM 18 installation root")
  elseif(DEFINED ENV{LLVM_ROOT})
    file(TO_CMAKE_PATH "$ENV{LLVM_ROOT}" _wind_llvm_root)
    string(REGEX REPLACE "/$" "" _wind_llvm_root "${_wind_llvm_root}")
    set(WIND_LLVM_ROOT "${_wind_llvm_root}" CACHE PATH "LLVM 18 installation root")
  endif()
endif()
if(NOT WIND_MSVC_DIR AND DEFINED ENV{VCToolsInstallDir})
  file(TO_CMAKE_PATH "$ENV{VCToolsInstallDir}" _wind_msvc_dir)
  string(REGEX REPLACE "/$" "" _wind_msvc_dir "${_wind_msvc_dir}")
  set(WIND_MSVC_DIR "${_wind_msvc_dir}" CACHE PATH "MSVC toolchain root")
endif()
if(NOT WIND_WINDOWS_SDK_DIR AND DEFINED ENV{WindowsSdkDir})
  file(TO_CMAKE_PATH "$ENV{WindowsSdkDir}" _wind_sdk_dir)
  string(REGEX REPLACE "/$" "" _wind_sdk_dir "${_wind_sdk_dir}")
  set(WIND_WINDOWS_SDK_DIR "${_wind_sdk_dir}" CACHE PATH "Windows SDK root")
endif()
if(NOT WIND_WINDOWS_SDK_VERSION AND DEFINED ENV{WindowsSDKVersion})
  set(_wind_sdk_version "$ENV{WindowsSDKVersion}")
  string(REGEX REPLACE "[\\/]$" "" _wind_sdk_version "${_wind_sdk_version}")
  set(WIND_WINDOWS_SDK_VERSION "${_wind_sdk_version}" CACHE STRING "Windows SDK version")
endif()

if(NOT WIND_LLVM_ROOT OR NOT WIND_MSVC_DIR OR NOT WIND_WINDOWS_SDK_DIR OR NOT WIND_WINDOWS_SDK_VERSION)
  message(FATAL_ERROR
    "Missing toolchain paths. Pass -DWIND_LLVM_ROOT=... -DWIND_MSVC_DIR=... "
    "-DWIND_WINDOWS_SDK_DIR=... -DWIND_WINDOWS_SDK_VERSION=... "
    "(or set LLVM_HOME/LLVM_ROOT, VCToolsInstallDir, WindowsSdkDir, WindowsSDKVersion).")
endif()

set(CMAKE_CXX_COMPILER "${WIND_LLVM_ROOT}/bin/clang-cl.exe" CACHE FILEPATH "clang-cl compiler")
set(CMAKE_LINKER "${WIND_LLVM_ROOT}/bin/lld-link.exe" CACHE FILEPATH "lld-link linker")
set(CMAKE_RC_COMPILER
    "${WIND_WINDOWS_SDK_DIR}/bin/${WIND_WINDOWS_SDK_VERSION}/x64/rc.exe"
    CACHE FILEPATH "Windows resource compiler")
set(CMAKE_MT "${WIND_LLVM_ROOT}/bin/llvm-mt.exe" CACHE FILEPATH "Manifest tool")

set(_wind_include_flags
    "/D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH"
    "/imsvc\"${WIND_MSVC_DIR}/include\""
    "/imsvc\"${WIND_WINDOWS_SDK_DIR}/Include/${WIND_WINDOWS_SDK_VERSION}/ucrt\""
    "/imsvc\"${WIND_WINDOWS_SDK_DIR}/Include/${WIND_WINDOWS_SDK_VERSION}/shared\""
    "/imsvc\"${WIND_WINDOWS_SDK_DIR}/Include/${WIND_WINDOWS_SDK_VERSION}/um\"")
string(REPLACE ";" " " _wind_include_flags "${_wind_include_flags}")
set(CMAKE_CXX_FLAGS_INIT "${_wind_include_flags}")

set(_wind_link_flags
    "/LIBPATH:\"${WIND_MSVC_DIR}/lib/x64\""
    "/LIBPATH:\"${WIND_WINDOWS_SDK_DIR}/Lib/${WIND_WINDOWS_SDK_VERSION}/ucrt/x64\""
    "/LIBPATH:\"${WIND_WINDOWS_SDK_DIR}/Lib/${WIND_WINDOWS_SDK_VERSION}/um/x64\"")
string(REPLACE ";" " " _wind_link_flags "${_wind_link_flags}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_wind_link_flags}")
