add_library(carto_geometry STATIC
    src/boolean.cpp
    src/bridge.cpp
    src/curve_path.cpp
    src/mesh.cpp
    src/modifier_stack.cpp
    src/primitives.cpp
    src/road_surface.cpp
    src/sign.cpp
    src/solidify.cpp
    src/subdivision.cpp
    src/sweep.cpp
    src/topology_edit.cpp
)

target_include_directories(carto_geometry
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(carto_geometry PUBLIC carto_core carto_attributes)
carto_target(carto_geometry)

install(TARGETS carto_geometry EXPORT CartographerTargets)
install(DIRECTORY include/ DESTINATION include)
