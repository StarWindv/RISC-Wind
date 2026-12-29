# SPDX-License-Identifier: Apache-2.0
# Modified for POSIX/macOS host support (2026); see NOTICE.
# SPDX-License-Identifier: Apache-2.0
# Modified for POSIX/macOS host support (2026); see NOTICE.
cmake_minimum_required(VERSION 3.20)
project(WindLLVM C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(WIND_LLVM_ROOT)
  list(APPEND CMAKE_PREFIX_PATH "${WIND_LLVM_ROOT}")
endif()
find_package(LLVM REQUIRED CONFIG)
message(STATUS "Using LLVM ${LLVM_PACKAGE_VERSION} from ${LLVM_DIR}")

set(_WIND_TABLEGEN_HINTS "${LLVM_TOOLS_BINARY_DIR}")
if(WIND_LLVM_ROOT)
  list(APPEND _WIND_TABLEGEN_HINTS "${WIND_LLVM_ROOT}/bin")
endif()
find_program(WIND_TABLEGEN NAMES llvm-tblgen llvm-tblgen.exe HINTS ${_WIND_TABLEGEN_HINTS})
if(NOT WIND_TABLEGEN)
  message(FATAL_ERROR "llvm-tblgen not found; install LLVM 18 tools or set -DWIND_TABLEGEN=...")
endif()
set(GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/gen")
file(MAKE_DIRECTORY "${GEN_DIR}")

add_custom_command(
  OUTPUT "${GEN_DIR}/WindGenInstrInfo.inc"
  COMMAND "${WIND_TABLEGEN}" -gen-instr-info
          -I "${LLVM_INCLUDE_DIRS}" -I "${CMAKE_CURRENT_SOURCE_DIR}"
          "${CMAKE_CURRENT_SOURCE_DIR}/Wind.td"
          -o "${GEN_DIR}/WindGenInstrInfo.inc"
  DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Wind.td"
  COMMENT "Generating Wind instruction info"
  VERBATIM
)

add_custom_command(
  OUTPUT "${GEN_DIR}/WindGenRegisterInfo.inc"
  COMMAND "${WIND_TABLEGEN}" -gen-register-info
          -I "${LLVM_INCLUDE_DIRS}" -I "${CMAKE_CURRENT_SOURCE_DIR}"
          "${CMAKE_CURRENT_SOURCE_DIR}/Wind.td"
          -o "${GEN_DIR}/WindGenRegisterInfo.inc"
  DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Wind.td"
  COMMENT "Generating Wind register info"
  VERBATIM
)

add_executable(windllc-llvm
  WindDriver.cpp
  WindTargetInfo.cpp
  WindMCTargetDesc.cpp
  WindRegisterInfo.cpp
  WindInstrInfo.cpp
  WindFrameLowering.cpp
  WindSubtarget.cpp
  WindISelLowering.cpp
  WindISelDAGToDAG.cpp
  WindExpandPseudos.cpp
  WindEmitPass.cpp
  WindTargetMachine.cpp
  "${GEN_DIR}/WindGenInstrInfo.inc"
  "${GEN_DIR}/WindGenRegisterInfo.inc"
)

target_include_directories(windllc-llvm PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${GEN_DIR}"
  ${LLVM_INCLUDE_DIRS}
)

separate_arguments(LLVM_DEFINITIONS_LIST NATIVE_COMMAND ${LLVM_DEFINITIONS})
target_compile_definitions(windllc-llvm PRIVATE ${LLVM_DEFINITIONS_LIST})
if(MSVC OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  target_compile_options(windllc-llvm PRIVATE -Wno-unused-parameter -Wno-missing-field-initializers)
endif()

set(WIND_LLVM_COMPONENTS
  LLVMAsmPrinter
  LLVMSelectionDAG
  LLVMCodeGen
  LLVMTarget
  LLVMScalarOpts
  LLVMInstCombine
  LLVMAggressiveInstCombine
  LLVMObjCARCOpts
  LLVMTransformUtils
  LLVMCodeGenTypes
  LLVMBitWriter
  LLVMAnalysis
  LLVMProfileData
  LLVMSymbolize
  LLVMDebugInfoDWARF
  LLVMDebugInfoMSF
  LLVMDebugInfoPDB
  LLVMDebugInfoBTF
  LLVMObject
  LLVMTextAPI
  LLVMMCParser
  LLVMIRReader
  LLVMAsmParser
  LLVMMC
  LLVMDebugInfoCodeView
  LLVMBitReader
  LLVMCore
  LLVMRemarks
  LLVMBitstreamReader
  LLVMBinaryFormat
  LLVMTargetParser
  LLVMSupport
  LLVMDemangle
)
if(WIN32)
  set(LLVM_LIBS "")
  foreach(lib ${WIND_LLVM_COMPONENTS})
    list(APPEND LLVM_LIBS "${LLVM_LIBRARY_DIR}/${lib}.lib")
  endforeach()
  target_link_libraries(windllc-llvm PRIVATE ${LLVM_LIBS}
    psapi shell32 ole32 uuid advapi32 ws2_32)
else()
  llvm_map_components_to_libnames(LLVM_LIBS
    asmprinter selectiondag codegen target scalaropts instcombine
    aggressiveinstcombine objcarcopts transformutils codegentypes bitwriter
    analysis profiledata symbolize debuginfodwarf debuginfomsf debuginfopdb
    debuginfobtf object textapi mcparser mc debuginfocodeview bitreader
    core remarks bitstreamreader binaryformat targetparser support demangle)
  target_link_libraries(windllc-llvm PRIVATE ${LLVM_LIBS})
endif()
