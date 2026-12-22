add_library(carto_procedural STATIC
    src/asset.cpp
    src/certificate.cpp
    src/generator.cpp
    src/inspection.cpp
    src/journal.cpp
    src/minimize.cpp
    src/recipe.cpp
    src/surface.cpp
    src/surface_asset.cpp
)

target_include_directories(carto_procedural
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(carto_procedural
    PUBLIC
        carto_core
        carto_assets
        carto_eval
)
carto_target(carto_procedural)

install(TARGETS carto_procedural EXPORT CartographerTargets)
install(DIRECTORY include/ DESTINATION include)
