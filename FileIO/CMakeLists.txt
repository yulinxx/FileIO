cmake_minimum_required(VERSION 4.3)

# --- 模块元信息 ---
set(LIB_NAME "FileIO")
set(LIB_FOLDER "Modules")
set(LIB_DESCRIPTION "File IO Library")
set(LIB_EXPORT_MACRO "FILEIO_EXPORTS")

# --- 版本（按模块独立）---
set(VERSION_MAJOR 1)
set(VERSION_MINOR 0)
set(VERSION_PATCH 0)
set(PROJECT_VERSION "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_PATCH}")

# --- 路径 ---
if(NOT APR_ROOT)
    get_filename_component(APR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
endif()
include("${APR_ROOT}/CMake/AprPaths.cmake")
include("${APR_ROOT}/CMake/Utils.cmake")

# --- 源文件 ---
# 先于 protobuf_generate 收集,因为需要先创建 target
file(GLOB_RECURSE LIB_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/Src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Src/*.cxx"
    "${CMAKE_CURRENT_SOURCE_DIR}/Src/*.cc"
)

file(GLOB_RECURSE LIB_DXFRW_SOURCES CONFIGURE_DEPENDS
    "${APR_THIRDPARTY_DIR}/libdxfrw/src/*.cpp"
)

file(GLOB_RECURSE LIB_HEADERS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/Include/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Include/*.hpp"
)
list(FILTER LIB_SOURCES EXCLUDE REGEX "${APR_SOURCE_EXCLUDE_REGEX}")
list(FILTER LIB_HEADERS EXCLUDE REGEX "${APR_HEADER_EXCLUDE_REGEX}")

# --- 原生格式（.apr/.apr3d）开关 ---
# OFF：不编译 native 源码、不链接 Engine/protobuf，供把 FileIO 复制到其它工程复用。
# 集成 CAD 构建（Main/UI 使用 native）必须保持 ON。
# 注：Include/FileIO 按目录整体导出，native 公共头在 OFF 时仍留在源码树，只是不编译、不链接。
option(FILEIO_NATIVE "Build native .apr/.apr3d support (requires Engine + protobuf)" ON)
if(NOT FILEIO_NATIVE)
    list(FILTER LIB_SOURCES EXCLUDE REGEX "/Src/(AprDocument|AprDocument3D|AprSerializer|AprEntitySerializer|AprCryptoProvider|ISyCryptoProvider|DocumentRecovery)\\.cpp$")
    list(FILTER LIB_SOURCES EXCLUDE REGEX "/Src/Internal/DurableIO\\.cpp$")
    list(FILTER LIB_SOURCES EXCLUDE REGEX "/Src/(Parsers/NativeParser|Writers/NativeWriter)\\.cpp$")
    message(STATUS "  Native .apr/.apr3d support: DISABLED (FILEIO_NATIVE=OFF)")
endif()

# --- 第三方依赖 ---
# 契约头（Engine/FioContract/*.h）是纯 POD、无链接符号：用一个 header-only
# interface target 提供 include 路径，这样 FILEIO_NATIVE=OFF 时不链接 EngineCommon
# 也能拿到中立 IR 契约。
if(NOT TARGET FioContract)
    add_library(FioContract INTERFACE)
    target_include_directories(FioContract INTERFACE "${APR_ENGINE_COMMON_DIR}/Include")
endif()

# 必需性由根 CMakeLists 的 vcpkg 预检统一把关（CMake/VcpkgPreflight.cmake）：
# 缺失时预检会汇总报错并给出安装命令，configure 在进入本模块之前就已失败，
# 因此这里保持原生 find_package 调用，确保模块模式包的结果变量（如
# WebP_LIBRARIES）留在目录作用域，避免被函数作用域吞掉导致链接缺库。
if(FILEIO_NATIVE)
    find_package(protobuf CONFIG REQUIRED)
endif()
find_package(NanoSVG CONFIG REQUIRED)
find_package(Stb REQUIRED)
find_package(WebP REQUIRED)
find_package(TIFF REQUIRED)

# FileIO 明确不依赖 Qt：解析/写出、位图解码、PDF 外部进程查找全部走标准 C++17
# 与仓库内的 Ut::BundleResources（header-only，仅 std::filesystem）。
# 若将来确需 Qt 能力，应优先评估放到 Utility 或宿主层，而不是直接加回本模块。

get_target_property(NANOSVG_INCLUDE_DIR NanoSVG::nanosvg INTERFACE_INCLUDE_DIRECTORIES)

# zlib 可选:用于 SVGZ (gzip 压缩 SVG) 支持
find_package(ZLIB QUIET)

# --- Protobuf 代码生成 ---
# 始终输出到构建目录，避免生成的中间文件污染源码树
set(PROTO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Proto")
set(PROTO_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/Generated/Proto")
file(MAKE_DIRECTORY ${PROTO_GEN_DIR})

set(PROTO_FILE "${PROTO_DIR}/AprDocument.proto")

# Engine 相关的 include / 链接只在 native 打开时需要；OFF 时契约头由 FioContract 提供。
set(FILEIO_ENGINE_PUBLIC_INCLUDE_DIRS "")
set(FILEIO_ENGINE_PRIVATE_INCLUDE_DIRS "")
set(FILEIO_ENGINE_PRIVATE_LIBS "")
set(FILEIO_PROTO_INCLUDE_DIRS "")
if(FILEIO_NATIVE)
    list(APPEND FILEIO_ENGINE_PUBLIC_INCLUDE_DIRS
        "${APR_ENGINE_COMMON_DIR}/Include"
        "${APR_ENGINE_COMMON_DIR}/Include/Engine")
    list(APPEND FILEIO_ENGINE_PRIVATE_INCLUDE_DIRS
        "${APR_ENGINE_2D_DIR}/Include"
        "${APR_ENGINE_2D_DIR}/Include/Engine2D"
        "${APR_ENGINE_3D_DIR}/Include")
    list(APPEND FILEIO_ENGINE_PRIVATE_LIBS
        EngineCommon
        Engine2D
        Engine3D
        protobuf::libprotobuf-lite)
    list(APPEND FILEIO_PROTO_INCLUDE_DIRS "${PROTO_GEN_DIR}")
endif()

# --- 统一入口创建 DLL ---
# 注意: source_group 已在统一入口内部处理(外部文件自动归入 External 组),
# libdxfrw 第三方源码将被自动归类,无需在此手动分组。
apr_add_shared_library(${LIB_NAME}
    FOLDER "${LIB_FOLDER}"
    DESCRIPTION "${LIB_DESCRIPTION}"
    EXPORT_MACRO "${LIB_EXPORT_MACRO}"
    VERSION_MAJOR ${VERSION_MAJOR}
    VERSION_MINOR ${VERSION_MINOR}
    VERSION_PATCH ${VERSION_PATCH}
    SOURCES ${LIB_SOURCES}
    HEADERS ${LIB_HEADERS}
    PUBLIC_INCLUDE_DIRS
        "${CMAKE_CURRENT_SOURCE_DIR}/Include"
        "${CMAKE_CURRENT_SOURCE_DIR}/Include/FileIO"
        ${FILEIO_ENGINE_PUBLIC_INCLUDE_DIRS}
    PRIVATE_INCLUDE_DIRS
        # protobuf/stb/nanosvg 只被 FileIO 实现使用，公开头不包含它们，
        # 不作为导出面传播（MainTests 需要的生成目录走 INTERFACE_APR_PROTO_GEN_DIR 属性）
        ${FILEIO_PROTO_INCLUDE_DIRS}
        "${Stb_INCLUDE_DIR}"
        "${NANOSVG_INCLUDE_DIR}"
        # libdxfrw 为 GPL-2.0-or-later，仅限 FileIO 内部使用，
        # 头文件路径不能出现在 PUBLIC_INCLUDE_DIRS 中，避免向下游扩散 GPL 头文件
        "${APR_THIRDPARTY_DIR}/libdxfrw/src"
        "${APR_THIRDPARTY_DIR}/libdxfrw/src/intern"
        ${FILEIO_ENGINE_PRIVATE_INCLUDE_DIRS}
        "${CMAKE_CURRENT_SOURCE_DIR}/Src/Internal"
        ${WebP_INCLUDE_DIRS}
        ${TIFF_INCLUDE_DIRS}
    PUBLIC_LINK_LIBRARIES
        Log
        FioContract
    PRIVATE_LINK_LIBRARIES
        # 核心解析器大量使用 Ut::Vec / Ut::Color：Utility 是 FileIO 的常驻依赖，
        # 与 Engine 无关（FILEIO_NATIVE=OFF 时仍然需要）。
        Utility
        ${FILEIO_ENGINE_PRIVATE_LIBS}
        NanoSVG::nanosvg
        ${WebP_LIBRARIES}
        TIFF::TIFF
)

# libdxfrw 第三方源码添加到目标(统一入口将其归入 External 源组)
# SKIP_UNITY_BUILD_INCLUSION：libdxfrw 多个 .cpp 各自在匿名命名空间定义了
# 同名辅助结构/函数（如 OperationErrorMapping / toUpperCase / readDxfIntInRange），
# Unity Build 把它们并进同一翻译单元会重定义报错。第三方源码单独成 TU。
set_source_files_properties(${LIB_DXFRW_SOURCES} PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
target_sources(${LIB_NAME} PRIVATE ${LIB_DXFRW_SOURCES})

# libdxfrw 不做 -Werror：它是第三方源码，告警不归属本项目（见 CMake/QualityGates.cmake）。
# 源文件属性只能在定义目标的目录里生效，所以必须写在这里，不能放到根目录统一处理。
if(APR_WERROR)
    if(MSVC)
        set_source_files_properties(${LIB_DXFRW_SOURCES} PROPERTIES COMPILE_OPTIONS "/WX-")
    else()
        set_source_files_properties(${LIB_DXFRW_SOURCES} PROPERTIES COMPILE_OPTIONS "-Wno-error")
    endif()
endif()

if(FILEIO_NATIVE)
    protobuf_generate(
        TARGET ${LIB_NAME}
        APPEND_PATH
        PROTOC_OUT_DIR "${PROTO_GEN_DIR}"
        PROTOS "${PROTO_FILE}"
    )

    # 暴露 protobuf 生成目录给下游目标（如 MainTests 需要直接编译 .pb.cc）
    set_target_properties(${LIB_NAME} PROPERTIES
        INTERFACE_APR_PROTO_GEN_DIR "${PROTO_GEN_DIR}"
    )
endif()

target_compile_definitions(${LIB_NAME} PRIVATE FILEIO_NATIVE=$<BOOL:${FILEIO_NATIVE}>)

# --- 可选模块条件块 ---
if(BUILD_GEOMODELCORE)
    target_link_libraries(${LIB_NAME} PRIVATE GeoModelCore)
    target_compile_definitions(${LIB_NAME} PRIVATE FILEIO_HAS_GEOMODELCORE=1)
    message(STATUS "  GeoModelCore (STEP import): ENABLED")
else()
    message(STATUS "  GeoModelCore (STEP import): DISABLED")
endif()

# 如果找到 zlib,链接并启用 SVGZ 支持
if(ZLIB_FOUND)
    target_link_libraries(${LIB_NAME} PUBLIC ZLIB::ZLIB)
    target_compile_definitions(${LIB_NAME} PRIVATE FILEIO_HAS_ZLIB)
endif()

# --- 单元测试 ---

apr_module_tests_enabled(FILEIO _fileio_tests)
if(_fileio_tests)
    enable_testing()
    find_package(GTest CONFIG REQUIRED)
    add_subdirectory(Test)
endif()

# --- 状态输出 ---
message(STATUS "[${LIB_NAME}]")
message(STATUS "  Version: ${PROJECT_VERSION}")
message(STATUS "  Platform: ${CMAKE_SYSTEM_NAME}(${CMAKE_SYSTEM_PROCESSOR})")
message(STATUS "  Build Type: ${CMAKE_BUILD_TYPE}")
message(STATUS "----------------------------------------")

set(FILEIO_EXPORT_PUBLIC_INCLUDE_DIRS
    "${CMAKE_CURRENT_SOURCE_DIR}/Include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Include/FileIO")
set(FILEIO_EXPORT_INTERFACE_LIBS "")
if(FILEIO_NATIVE)
    list(APPEND FILEIO_EXPORT_PUBLIC_INCLUDE_DIRS
        "${APR_ENGINE_COMMON_DIR}/Include"
        "${APR_ENGINE_COMMON_DIR}/Include/Engine")
    set(FILEIO_EXPORT_INTERFACE_LIBS EngineCommon::EngineCommon)
endif()

apr_export_imported_target(${LIB_NAME}
    LIB_NAME "${LIB_NAME}"
    PUBLIC_INCLUDE_DIRS
        ${FILEIO_EXPORT_PUBLIC_INCLUDE_DIRS}
    INTERFACE_LINK_LIBRARIES
        # 公开头只依赖 EngineCommon（FioTypes.h 转发中立 IR 契约），
        # protobuf/nanosvg 是纯实现依赖，不再通过导出面传播头文件或库
        ${FILEIO_EXPORT_INTERFACE_LIBS}
)