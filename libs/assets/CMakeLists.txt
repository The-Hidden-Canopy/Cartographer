add_library(carto_assets STATIC
    src/asset_lock.cpp
    src/blob_store.cpp
    src/native_package.cpp
    src/texture.cpp
    src/texture_atlas.cpp
    src/texture_channel_pack.cpp
    src/texture_image_decoder.cpp
    src/texture_mip.cpp
    src/texture_paint.cpp
    src/texture_source.cpp
    src/texture_decode.cpp
    src/hdr_environment.cpp
    src/source_registry.cpp
)

# Zstandard is opt-in until the shipped dependency is selected and qualified.
# Raw indexed packages remain readable and writable without it; compressed
# entries fail explicitly instead of silently treating compressed bytes as raw.
option(CARTO_NATIVE_PACKAGE_ZSTD "Enable Zstandard native package blocks" OFF)
if(CARTO_NATIVE_PACKAGE_ZSTD)
    find_path(CARTO_NATIVE_ZSTD_INCLUDE_DIR NAMES zstd.h REQUIRED)
    find_library(CARTO_NATIVE_ZSTD_LIBRARY NAMES zstd libzstd REQUIRED)
    target_include_directories(carto_assets PRIVATE ${CARTO_NATIVE_ZSTD_INCLUDE_DIR})
    target_link_libraries(carto_assets PRIVATE ${CARTO_NATIVE_ZSTD_LIBRARY})
    target_compile_definitions(carto_assets PRIVATE CARTO_NATIVE_ZSTD=1)
endif()
if(WIN32)
    target_link_libraries(carto_assets PRIVATE windowscodecs ole32)
endif()

target_include_directories(carto_assets
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(carto_assets PUBLIC carto_core carto_botanical_contract)
if(WIN32)
    target_link_libraries(carto_assets PRIVATE windowscodecs ole32)
endif()
carto_target(carto_assets)

install(TARGETS carto_assets EXPORT CartographerTargets)
install(DIRECTORY include/ DESTINATION include)
