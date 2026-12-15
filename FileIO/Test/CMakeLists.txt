# FileIO模块单元测试配置

find_package(GTest CONFIG REQUIRED)

include(GoogleTest)

file(GLOB_RECURSE FILEIO_TEST_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cxx"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cc"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.c"
)

# FILEIO_NATIVE=OFF：native（.apr/.apr3d）相关用例连同依赖 Engine2D 的集成用例一起排除。
if(NOT FILEIO_NATIVE)
    list(FILTER FILEIO_TEST_SOURCES EXCLUDE REGEX
        "(AprSerializerTests|DocumentRecoveryTests|DurableSaveTests|ProcessModelSnapshotTests|DxfEngineRoundTripTests|NativeDocumentRegressionTests)\\.cpp$")
endif()

add_executable(FileIOTests ${FILEIO_TEST_SOURCES}
    # 内部实现文件：IrProjector 是 DLL 内部的 IR 投影层，不带 FILEIO_API 导出宏
    # （给内含 std::vector 的内部类加 dllexport 会把布局纳入 ABI 约束，得不偿失）。
    # 因此直接把源文件编进测试可执行文件来测，而不是为了测试去导出它。
    "${CMAKE_CURRENT_SOURCE_DIR}/../Src/Internal/IrProjector.cpp"
)

target_compile_features(FileIOTests PRIVATE cxx_std_17)

target_include_directories(FileIOTests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../Include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../Include/FileIO"
    "${CMAKE_CURRENT_SOURCE_DIR}/../Src/Internal"
)
if(FILEIO_NATIVE)
    target_include_directories(FileIOTests PRIVATE
        # 依赖 Engine 的集成用例（DXF 轮廓填充、native 文档）
        "${APR_ENGINE_2D_DIR}/Include"
        "${APR_ENGINE_3D_DIR}/Include")
endif()

# 图元级序列化兼容测试直接构造 EntityData：需要 protobuf 生成目录与内部头文件。
# 生成的 pb.cc 未从 FileIO DLL 导出符号，这里把同一份生成源编进测试可执行文件，
# 仅用于构造测试消息，不参与产品运行路径。
if(FILEIO_NATIVE)
    get_target_property(FILEIO_PROTO_GEN_DIR FileIO INTERFACE_APR_PROTO_GEN_DIR)
endif()
if(FILEIO_NATIVE AND FILEIO_PROTO_GEN_DIR)
    target_include_directories(FileIOTests PRIVATE
        "${FILEIO_PROTO_GEN_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../Src"
    )
    # 用目标属性里的生成目录，避免依赖父目录作用域里的同名变量
    target_sources(FileIOTests PRIVATE "${FILEIO_PROTO_GEN_DIR}/AprDocument.pb.cc")
    target_link_libraries(FileIOTests PRIVATE protobuf::libprotobuf-lite)
endif()

target_link_libraries(FileIOTests PRIVATE
    FileIO
    Log
    GTest::gtest
    GTest::gtest_main
    ${WebP_LIBRARIES}
    TIFF::TIFF
)
target_include_directories(FileIOTests PRIVATE ${WebP_INCLUDE_DIRS})
if(BUILD_GEOMODELCORE)
    target_compile_definitions(FileIOTests PRIVATE FILEIO_HAS_GEOMODELCORE=1)
endif()
if(FILEIO_NATIVE)
    target_link_libraries(FileIOTests PRIVATE Engine2D Engine3D)
endif()
target_compile_definitions(FileIOTests PRIVATE FILEIO_NATIVE=$<BOOL:${FILEIO_NATIVE}>)

# --- 测试运行期的 DLL 依赖 ---
# FileIO 依赖一批 vcpkg 第三方 DLL（protobuf / tiff / webp / freetype 等），
# Engine2D 还间接需要 Qt6Core.dll。Config.cmake 里的 set(ENV{PATH} ...) 只在 configure
# 期生效，ctest 运行期不继承，结果是测试可执行文件能编出来但一启动就 0xc0000135
# (STATUS_DLL_NOT_FOUND)。
#
# 这里不去改 PATH，而是把依赖 DLL 直接拷到可执行文件旁边——Windows 的 DLL 搜索顺序里
# 可执行文件所在目录优先级最高，这样无论从哪个 shell、用什么环境变量跑 ctest 都能起来。
# $<TARGET_RUNTIME_DLLS:...> 会自动展开该目标传递依赖到的全部 imported SHARED 库，
# 不需要手写第三方库清单，新增依赖时也不用同步维护。
#
# 用 -t <目标目录> 的形式而不是把目录放末尾：全静态配置下（如 BUILD_SHARED_LIBS=OFF）
# 该表达式会展开成空列表，若目录在末尾就只剩一个参数、copy_if_different 直接报错；
# 目标目录在前时空列表天然安全。
if(WIN32)
    add_custom_command(TARGET FileIOTests POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                -t "$<TARGET_FILE_DIR:FileIOTests>" "$<TARGET_RUNTIME_DLLS:FileIOTests>"
        COMMAND_EXPAND_LISTS
        COMMENT "Copying runtime DLL dependencies next to FileIOTests"
    )
endif()

# 每个测试程序注册一个 CTest 入口，运行期 DLL 依赖由上方拷贝规则处理。
apr_register_gtest(FileIOTests
    PROPERTIES LABELS "io fileio")

set_property(TARGET FileIOTests PROPERTY FOLDER "Tests")

if(MSVC)
    target_compile_options(FileIOTests PRIVATE /utf-8)
endif()
