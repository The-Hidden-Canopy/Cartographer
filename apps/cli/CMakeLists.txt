add_executable(cartographer_cli
    main.cpp
)

target_link_libraries(cartographer_cli
    PRIVATE
        carto_core
        carto_scene
        carto_geometry
        carto_project
        carto_editor
        carto_render
        carto_application
        carto_ui
        carto_io
        carto_production
        carto_providers
        carto_procedural
        carto_plugin_package
        carto_web_geometry_compile
        carto_web_geometry_package
)

carto_target(cartographer_cli)

if(TARGET carto_d3d12_bake)
    target_link_libraries(cartographer_cli PRIVATE carto_d3d12_bake)
    target_compile_definitions(cartographer_cli PRIVATE CARTO_CLI_HAS_D3D12_BAKE=1)
else()
    target_compile_definitions(cartographer_cli PRIVATE CARTO_CLI_HAS_D3D12_BAKE=0)
endif()

install(TARGETS cartographer_cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(TARGET carto_d3d12_scene)
    add_executable(cartographer_scene_render scene_render.cpp)
    target_link_libraries(cartographer_scene_render PRIVATE carto_d3d12_scene)
    carto_target(cartographer_scene_render)
    install(TARGETS cartographer_scene_render RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

if(TARGET carto_d3d12_viewport)
    add_executable(cartographer_authoring_review authoring_review.cpp)
    target_link_libraries(cartographer_authoring_review PRIVATE carto_d3d12_viewport)
    carto_target(cartographer_authoring_review)
    install(TARGETS cartographer_authoring_review RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

# Explicit opt-in private linked-scene provider (CARTO_LINKED_SCENE_PROVIDER_ROOT,
# defined at the top level); without it linked scenes refuse.
if(TARGET carto_linked_scene_provider)
    target_compile_definitions(cartographer_cli PRIVATE CARTO_CLI_HAS_LINKED_SCENE_PROVIDER=1)
    target_link_libraries(cartographer_cli PRIVATE carto_linked_scene_provider)
endif()

# Explicit opt-in surface generators (CARTO_SURFACE_PROVIDER_ROOT).
if(TARGET carto_surface_provider)
    target_compile_definitions(cartographer_cli PRIVATE CARTO_HAS_SURFACE_PROVIDER=1)
    target_link_libraries(cartographer_cli PRIVATE carto_surface_provider)
endif()
