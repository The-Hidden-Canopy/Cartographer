add_library(carto_geo_interchange STATIC
    src/shapefile.cpp
    src/planet_cook.cpp
)

target_include_directories(carto_geo_interchange
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(carto_geo_interchange PUBLIC carto_core carto_assets)
carto_target(carto_geo_interchange)

install(TARGETS carto_geo_interchange EXPORT CartographerTargets)
install(DIRECTORY include/ DESTINATION include)

if(CARTO_BUILD_CLI)
    add_executable(cartographer_planet_cook ${PROJECT_SOURCE_DIR}/apps/planet_cook/main.cpp)
    target_link_libraries(cartographer_planet_cook PRIVATE carto_geo_interchange)
    carto_target(cartographer_planet_cook)
    install(TARGETS cartographer_planet_cook)
endif()
