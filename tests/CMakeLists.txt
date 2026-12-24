add_executable(cartographer_agent_edge_bevel_tests agent_edge_bevel_tests.cpp)
target_link_libraries(cartographer_agent_edge_bevel_tests PRIVATE carto_agent carto_application carto_ui)
carto_target(cartographer_agent_edge_bevel_tests)
add_test(NAME cartographer_agent_edge_bevel_tests COMMAND cartographer_agent_edge_bevel_tests)

add_executable(cartographer_agent_edge_checkpoint_tests agent_edge_checkpoint_tests.cpp)
target_link_libraries(cartographer_agent_edge_checkpoint_tests PRIVATE carto_agent carto_application)
carto_target(cartographer_agent_edge_checkpoint_tests)
add_test(NAME cartographer_agent_edge_checkpoint_tests COMMAND cartographer_agent_edge_checkpoint_tests)


add_executable(cartographer_agent_workbench_tests
    agent_workbench_tests.cpp
)
target_link_libraries(cartographer_agent_workbench_tests
    PRIVATE
        carto_agent
        carto_application
        carto_ui
)
carto_target(cartographer_agent_workbench_tests)
add_test(NAME cartographer_agent_workbench_tests COMMAND cartographer_agent_workbench_tests)

add_executable(cartographer_scene_query_tests
    scene_query_tests.cpp
)
target_link_libraries(cartographer_scene_query_tests
    PRIVATE
        carto_agent
        carto_application
)
carto_target(cartographer_scene_query_tests)
add_test(NAME cartographer_scene_query_tests COMMAND cartographer_scene_query_tests)

add_executable(cartographer_frontend_selection_wiring_tests frontend_selection_wiring_tests.cpp)
target_link_libraries(cartographer_frontend_selection_wiring_tests PRIVATE carto_ui)
carto_target(cartographer_frontend_selection_wiring_tests)
add_test(NAME cartographer_frontend_selection_wiring_tests COMMAND cartographer_frontend_selection_wiring_tests)

add_executable(cartographer_frontend_asset_wiring_tests frontend_asset_wiring_tests.cpp)
target_link_libraries(cartographer_frontend_asset_wiring_tests PRIVATE carto_ui)
carto_target(cartographer_frontend_asset_wiring_tests)
add_test(NAME cartographer_frontend_asset_wiring_tests COMMAND cartographer_frontend_asset_wiring_tests)

add_executable(cartographer_frontend_inspector_wiring_tests frontend_inspector_wiring_tests.cpp)
target_link_libraries(cartographer_frontend_inspector_wiring_tests PRIVATE carto_ui)
carto_target(cartographer_frontend_inspector_wiring_tests)
add_test(NAME cartographer_frontend_inspector_wiring_tests COMMAND cartographer_frontend_inspector_wiring_tests)

add_executable(cartographer_tests
    test_main.cpp
)

add_executable(cartographer_hydro_tests
    hydro_tests.cpp
)
target_link_libraries(cartographer_hydro_tests
    PRIVATE
        carto_hydro
)
carto_target(cartographer_hydro_tests)
add_test(NAME cartographer_hydro_tests COMMAND cartographer_hydro_tests)

add_executable(cartographer_curve_path_tests
    curve_path_tests.cpp
)
target_link_libraries(cartographer_curve_path_tests
    PRIVATE
        carto_geometry
)
carto_target(cartographer_curve_path_tests)
add_test(NAME cartographer_curve_path_tests COMMAND cartographer_curve_path_tests)

add_executable(cartographer_subdivision_color_tests subdivision_color_tests.cpp)
target_link_libraries(cartographer_subdivision_color_tests PRIVATE carto_geometry)
carto_target(cartographer_subdivision_color_tests)
add_test(NAME cartographer_subdivision_color_tests COMMAND cartographer_subdivision_color_tests)

add_executable(cartographer_modifier_stack_tests modifier_stack_tests.cpp)
target_link_libraries(cartographer_modifier_stack_tests PRIVATE carto_geometry)
carto_target(cartographer_modifier_stack_tests)
add_test(NAME cartographer_modifier_stack_tests COMMAND cartographer_modifier_stack_tests)

if(TARGET cartographer_cli)
    add_test(
        NAME cartographer_contract_cli_tests
        COMMAND
            ${CMAKE_COMMAND}
            "-DCARTO_CLI=$<TARGET_FILE:cartographer_cli>"
            "-DCARTO_FIXTURE_PROJECT=${PROJECT_SOURCE_DIR}/examples/first-block/first-block.carto"
            "-DCARTO_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/run_contract_cli_tests.cmake"
    )
endif()

add_executable(cartographer_project_upgrade_tests project_upgrade_tests.cpp)
target_link_libraries(cartographer_project_upgrade_tests PRIVATE carto_application)
target_compile_definitions(cartographer_project_upgrade_tests PRIVATE
    CARTO_FIRST_BLOCK_FIXTURE="${PROJECT_SOURCE_DIR}/examples/first-block/first-block.carto")
carto_target(cartographer_project_upgrade_tests)
add_test(NAME cartographer_project_upgrade_tests COMMAND cartographer_project_upgrade_tests)

add_executable(cartographer_adjacent_bevel_reference_tests adjacent_bevel_reference_tests.cpp)
target_link_libraries(cartographer_adjacent_bevel_reference_tests PRIVATE carto_geometry)
carto_target(cartographer_adjacent_bevel_reference_tests)
add_test(NAME cartographer_adjacent_bevel_reference_tests COMMAND cartographer_adjacent_bevel_reference_tests)

add_executable(cartographer_face_region_extrusion_tests face_region_extrusion_tests.cpp)
target_link_libraries(cartographer_face_region_extrusion_tests PRIVATE carto_mesh_attributes)
carto_target(cartographer_face_region_extrusion_tests)
add_test(NAME cartographer_face_region_extrusion_tests COMMAND cartographer_face_region_extrusion_tests)

add_executable(cartographer_surface_contact_identity_tests surface_contact_identity_tests.cpp)
target_link_libraries(cartographer_surface_contact_identity_tests PRIVATE carto_geometry)
carto_target(cartographer_surface_contact_identity_tests)
add_test(NAME cartographer_surface_contact_identity_tests COMMAND cartographer_surface_contact_identity_tests)

add_executable(cartographer_coordinate_policy_digest_tests coordinate_policy_digest_tests.cpp)
target_link_libraries(cartographer_coordinate_policy_digest_tests PRIVATE carto_character)
carto_target(cartographer_coordinate_policy_digest_tests)
add_test(NAME cartographer_coordinate_policy_digest_tests COMMAND cartographer_coordinate_policy_digest_tests)

add_executable(cartographer_subdivision_editor_tests subdivision_editor_tests.cpp)
target_link_libraries(cartographer_subdivision_editor_tests PRIVATE carto_application carto_io)
carto_target(cartographer_subdivision_editor_tests)
add_test(NAME cartographer_subdivision_editor_tests COMMAND cartographer_subdivision_editor_tests)

add_executable(cartographer_application_tests
    application_tests.cpp
)

add_executable(cartographer_long_path_recovery_inventory_tests long_path_recovery_inventory_tests.cpp)
target_link_libraries(cartographer_long_path_recovery_inventory_tests PRIVATE carto_application)
carto_target(cartographer_long_path_recovery_inventory_tests)
add_test(NAME cartographer_long_path_recovery_inventory_tests COMMAND cartographer_long_path_recovery_inventory_tests)

add_executable(cartographer_create_only_save_tests create_only_save_tests.cpp)
target_link_libraries(cartographer_create_only_save_tests PRIVATE carto_application carto_journal)
carto_target(cartographer_create_only_save_tests)
add_test(NAME cartographer_create_only_save_tests COMMAND cartographer_create_only_save_tests)

add_executable(cartographer_editor_multi_face_deletion_tests
    editor_multi_face_deletion_tests.cpp)
target_link_libraries(cartographer_editor_multi_face_deletion_tests PRIVATE carto_application carto_journal)
carto_target(cartographer_editor_multi_face_deletion_tests)
add_test(NAME cartographer_editor_multi_face_deletion_tests
    COMMAND cartographer_editor_multi_face_deletion_tests)

add_executable(cartographer_native_scene_import_tests
    application_native_import_sprint_tests.cpp
)
target_link_libraries(cartographer_native_scene_import_tests PRIVATE
    carto_application carto_ui carto_io carto_editor carto_project carto_assets carto_production)
target_include_directories(cartographer_native_scene_import_tests
    PRIVATE ${PROJECT_SOURCE_DIR}/apps/desktop)
carto_target(cartographer_native_scene_import_tests)
add_test(NAME cartographer_native_scene_import_tests
    COMMAND cartographer_native_scene_import_tests)

add_executable(cartographer_history_atomicity_sprint2_tests
    application_history_atomicity_sprint2_tests.cpp)
target_link_libraries(cartographer_history_atomicity_sprint2_tests PRIVATE
    carto_application carto_editor carto_project carto_assets carto_journal)
carto_target(cartographer_history_atomicity_sprint2_tests)
add_test(NAME cartographer_history_atomicity_sprint2_tests
    COMMAND cartographer_history_atomicity_sprint2_tests)

add_executable(cartographer_journal_provenance_sprint2_tests
    application_journal_provenance_sprint2_tests.cpp)
target_link_libraries(cartographer_journal_provenance_sprint2_tests PRIVATE
    carto_application carto_project carto_journal)
carto_target(cartographer_journal_provenance_sprint2_tests)
add_test(NAME cartographer_journal_provenance_sprint2_tests
    COMMAND cartographer_journal_provenance_sprint2_tests)

add_executable(cartographer_project_locked_mesh_sprint2_tests
    project_locked_mesh_sprint2_tests.cpp)
target_link_libraries(cartographer_project_locked_mesh_sprint2_tests PRIVATE
    carto_application carto_journal)
carto_target(cartographer_project_locked_mesh_sprint2_tests)
add_test(NAME cartographer_project_locked_mesh_sprint2_tests
    COMMAND cartographer_project_locked_mesh_sprint2_tests)

add_executable(cartographer_source_registry_v4_sprint2_tests
    source_registry_v4_sprint2_tests.cpp)
target_link_libraries(cartographer_source_registry_v4_sprint2_tests PRIVATE carto_assets)
carto_target(cartographer_source_registry_v4_sprint2_tests)
add_test(NAME cartographer_source_registry_v4_sprint2_tests
    COMMAND cartographer_source_registry_v4_sprint2_tests)

add_executable(cartographer_texture_image_decoder_sprint2_tests
    texture_image_decoder_sprint2_tests.cpp)
target_link_libraries(cartographer_texture_image_decoder_sprint2_tests PRIVATE carto_assets)
carto_target(cartographer_texture_image_decoder_sprint2_tests)
add_test(NAME cartographer_texture_image_decoder_sprint2_tests
    COMMAND cartographer_texture_image_decoder_sprint2_tests)

add_executable(cartographer_render_architecture_tests
    render_architecture_tests.cpp
)

add_executable(cartographer_authoring_viewport_tests authoring_viewport_tests.cpp)
target_link_libraries(cartographer_authoring_viewport_tests PRIVATE carto_production carto_ui)
carto_target(cartographer_authoring_viewport_tests)
add_test(NAME cartographer_authoring_viewport_tests COMMAND cartographer_authoring_viewport_tests)

add_executable(cartographer_authoring_material_tests authoring_material_tests.cpp)
target_link_libraries(cartographer_authoring_material_tests PRIVATE carto_production carto_ui)
carto_target(cartographer_authoring_material_tests)
add_test(NAME cartographer_authoring_material_tests COMMAND cartographer_authoring_material_tests)

add_executable(cartographer_authoring_surface_tests authoring_surface_tests.cpp)
target_link_libraries(cartographer_authoring_surface_tests PRIVATE carto_production carto_ui)
if(TARGET carto_d3d12_viewport)
    target_link_libraries(cartographer_authoring_surface_tests PRIVATE carto_d3d12_viewport)
    target_compile_definitions(cartographer_authoring_surface_tests PRIVATE CARTO_AUTHORING_MASKED_FUR_GPU=1)
endif()
carto_target(cartographer_authoring_surface_tests)
add_test(NAME cartographer_authoring_surface_tests COMMAND cartographer_authoring_surface_tests)
add_executable(cartographer_authoring_texture_snapshot_tests authoring_texture_snapshot_tests.cpp)
target_link_libraries(cartographer_authoring_texture_snapshot_tests PRIVATE carto_production carto_ui)
carto_target(cartographer_authoring_texture_snapshot_tests)
add_test(NAME cartographer_authoring_texture_snapshot_tests COMMAND cartographer_authoring_texture_snapshot_tests)
add_executable(cartographer_authoring_shadow_tests authoring_shadow_tests.cpp)
target_link_libraries(cartographer_authoring_shadow_tests PRIVATE carto_production)
carto_target(cartographer_authoring_shadow_tests)
add_test(NAME cartographer_authoring_shadow_tests COMMAND cartographer_authoring_shadow_tests)
add_executable(cartographer_authoring_environment_tests authoring_environment_tests.cpp)
target_link_libraries(cartographer_authoring_environment_tests PRIVATE carto_production carto_ui)
carto_target(cartographer_authoring_environment_tests)
add_test(NAME cartographer_authoring_environment_tests COMMAND cartographer_authoring_environment_tests)

add_executable(cartographer_low_roughness_tests low_roughness_tests.cpp)
target_link_libraries(cartographer_low_roughness_tests PRIVATE carto_production)
carto_target(cartographer_low_roughness_tests)
add_test(NAME cartographer_low_roughness_cpu_tests COMMAND cartographer_low_roughness_tests)
add_test(NAME cartographer_low_roughness_environment_tests COMMAND cartographer_low_roughness_tests --environment)
if(TARGET carto_d3d12_viewport)
    target_link_libraries(cartographer_low_roughness_tests PRIVATE carto_d3d12_viewport)
    target_compile_definitions(cartographer_low_roughness_tests PRIVATE CARTO_LOW_ROUGHNESS_GPU=1)
    add_test(NAME cartographer_low_roughness_gpu_tests COMMAND cartographer_low_roughness_tests --gpu)
    set_tests_properties(cartographer_low_roughness_gpu_tests PROPERTIES TIMEOUT 180 LABELS "GPU")
endif()

add_executable(cartographer_authoring_temporal_tests authoring_temporal_tests.cpp)
target_link_libraries(cartographer_authoring_temporal_tests PRIVATE carto_production)
carto_target(cartographer_authoring_temporal_tests)
add_test(NAME cartographer_authoring_temporal_tests COMMAND cartographer_authoring_temporal_tests)
add_executable(cartographer_authoring_realism_scene authoring_realism_scene.cpp)
target_link_libraries(cartographer_authoring_realism_scene PRIVATE carto_production)
carto_target(cartographer_authoring_realism_scene)

add_executable(cartographer_kernel_evidence_tests
    kernel_evidence_tests.cpp
)
target_link_libraries(cartographer_kernel_evidence_tests
    PRIVATE
        carto_device
        carto_gpu
)
carto_target(cartographer_kernel_evidence_tests)
add_test(NAME cartographer_kernel_evidence_tests COMMAND cartographer_kernel_evidence_tests)

add_executable(cartographer_evaluation_attributes_tests
    evaluation_attributes_tests.cpp
)
target_link_libraries(cartographer_evaluation_attributes_tests
    PRIVATE
        carto_eval
        carto_attributes
        carto_mesh_attributes
)
carto_target(cartographer_evaluation_attributes_tests)
add_test(NAME cartographer_evaluation_attributes_tests COMMAND cartographer_evaluation_attributes_tests)

add_executable(cartographer_production_closure_tests
    production_closure_tests.cpp
)
target_link_libraries(cartographer_production_closure_tests
    PRIVATE
        carto_production
)
carto_target(cartographer_production_closure_tests)
add_test(NAME cartographer_production_closure_tests COMMAND cartographer_production_closure_tests)


add_executable(cartographer_biological_authoring_tests
    biological_authoring_tests.cpp
)
target_link_libraries(cartographer_biological_authoring_tests
    PRIVATE
        carto_biological
)
carto_target(cartographer_biological_authoring_tests)
add_test(NAME cartographer_biological_authoring_tests
    COMMAND cartographer_biological_authoring_tests)

add_executable(cartographer_obj_uv_tests obj_uv_tests.cpp)
target_link_libraries(cartographer_obj_uv_tests PRIVATE carto_io)
carto_target(cartographer_obj_uv_tests)
add_test(NAME cartographer_obj_uv_tests COMMAND cartographer_obj_uv_tests)

add_executable(cartographer_biological_provider_contract_tests
    biological_provider_contract_tests.cpp
)
target_link_libraries(cartographer_biological_provider_contract_tests
    PRIVATE
        carto_biological
)
carto_target(cartographer_biological_provider_contract_tests)
add_test(NAME cartographer_biological_provider_contract_tests
    COMMAND cartographer_biological_provider_contract_tests)

add_executable(cartographer_production_authoring_tests
    production_authoring_tests.cpp
)
target_link_libraries(cartographer_production_authoring_tests
    PRIVATE
        carto_production_authoring
)
carto_target(cartographer_production_authoring_tests)
add_test(NAME cartographer_production_authoring_tests
    COMMAND cartographer_production_authoring_tests)

add_executable(cartographer_drape_contract_tests
    drape_contract_tests.cpp
)
target_link_libraries(cartographer_drape_contract_tests
    PRIVATE
        carto_production_authoring
)
carto_target(cartographer_drape_contract_tests)
add_test(NAME cartographer_drape_contract_tests
    COMMAND cartographer_drape_contract_tests)

add_executable(cartographer_procedural_contract_tests
    procedural_contract_tests.cpp
)
target_link_libraries(cartographer_procedural_contract_tests
    PRIVATE
        carto_procedural
)
carto_target(cartographer_procedural_contract_tests)
add_test(NAME cartographer_procedural_contract_tests
    COMMAND cartographer_procedural_contract_tests)

add_executable(cartographer_procedural_surface_tests
    procedural_surface_tests.cpp
)
target_link_libraries(cartographer_procedural_surface_tests
    PRIVATE
        carto_procedural
)
carto_target(cartographer_procedural_surface_tests)
add_test(NAME cartographer_procedural_surface_tests
    COMMAND cartographer_procedural_surface_tests)

add_executable(cartographer_procedural_inspection_tests
    procedural_inspection_tests.cpp
)
target_link_libraries(cartographer_procedural_inspection_tests
    PRIVATE
        carto_procedural
)
carto_target(cartographer_procedural_inspection_tests)
add_test(NAME cartographer_procedural_inspection_tests
    COMMAND cartographer_procedural_inspection_tests)

add_executable(cartographer_procedural_minimize_tests
    procedural_minimize_tests.cpp
)
target_link_libraries(cartographer_procedural_minimize_tests
    PRIVATE
        carto_procedural
)
carto_target(cartographer_procedural_minimize_tests)
add_test(NAME cartographer_procedural_minimize_tests
    COMMAND cartographer_procedural_minimize_tests)

add_executable(cartographer_procedural_production_evidence_tests
    procedural_production_evidence_tests.cpp
)
target_link_libraries(cartographer_procedural_production_evidence_tests
    PRIVATE
        carto_procedural
)
carto_target(cartographer_procedural_production_evidence_tests)
add_test(NAME cartographer_procedural_production_evidence_tests
    COMMAND cartographer_procedural_production_evidence_tests)

add_executable(cartographer_engineering_tests
    engineering_tests.cpp
)
target_link_libraries(cartographer_engineering_tests
    PRIVATE
        carto_engineering
        carto_application
        carto_ui
)
carto_target(cartographer_engineering_tests)
add_test(NAME cartographer_engineering_tests COMMAND cartographer_engineering_tests)

add_executable(cartographer_drafting_tests
    drafting_tests.cpp
)
target_link_libraries(cartographer_drafting_tests PRIVATE carto_engineering)
carto_target(cartographer_drafting_tests)
add_test(NAME cartographer_drafting_tests COMMAND cartographer_drafting_tests)

add_executable(cartographer_condition_authoring_tests
    condition_authoring_tests.cpp
)
target_link_libraries(cartographer_condition_authoring_tests
    PRIVATE
        carto_condition_authoring
        carto_application
        carto_ui
)
carto_target(cartographer_condition_authoring_tests)
add_test(NAME cartographer_condition_authoring_tests
    COMMAND cartographer_condition_authoring_tests)

add_executable(cartographer_condition_prefab_snapshot_tests
    condition_prefab_snapshot_tests.cpp
)
target_link_libraries(cartographer_condition_prefab_snapshot_tests PRIVATE carto_condition_authoring)
carto_target(cartographer_condition_prefab_snapshot_tests)
add_test(NAME cartographer_condition_prefab_snapshot_tests COMMAND cartographer_condition_prefab_snapshot_tests)

add_executable(cartographer_condition_prefab_placement_tests
    condition_prefab_placement_tests.cpp
)
target_link_libraries(cartographer_condition_prefab_placement_tests
    PRIVATE carto_condition_authoring carto_application carto_ui)
carto_target(cartographer_condition_prefab_placement_tests)
add_test(NAME cartographer_condition_prefab_placement_tests
    COMMAND cartographer_condition_prefab_placement_tests)

add_executable(cartographer_prefab_socket_tests
    prefab_socket_tests.cpp
)
target_link_libraries(cartographer_prefab_socket_tests PRIVATE carto_condition_authoring)
carto_target(cartographer_prefab_socket_tests)
add_test(NAME cartographer_prefab_socket_tests COMMAND cartographer_prefab_socket_tests)

add_executable(cartographer_prefab_rebase_tests
    prefab_rebase_tests.cpp
)
target_link_libraries(cartographer_prefab_rebase_tests PRIVATE carto_condition_authoring)
carto_target(cartographer_prefab_rebase_tests)
add_test(NAME cartographer_prefab_rebase_tests COMMAND cartographer_prefab_rebase_tests)

add_executable(cartographer_utility_network_tests
    utility_network_tests.cpp
)
target_link_libraries(cartographer_utility_network_tests PRIVATE carto_condition_authoring)
carto_target(cartographer_utility_network_tests)
add_test(NAME cartographer_utility_network_tests COMMAND cartographer_utility_network_tests)

add_executable(cartographer_district_topology_tests
    district_topology_tests.cpp
)
target_link_libraries(cartographer_district_topology_tests PRIVATE carto_condition_authoring)
carto_target(cartographer_district_topology_tests)
add_test(NAME cartographer_district_topology_tests COMMAND cartographer_district_topology_tests)

add_executable(cartographer_site_parcel_tests
    site_parcel_tests.cpp
)
target_link_libraries(cartographer_site_parcel_tests PRIVATE carto_condition_authoring)
carto_target(cartographer_site_parcel_tests)
add_test(NAME cartographer_site_parcel_tests COMMAND cartographer_site_parcel_tests)

add_executable(cartographer_condition_authoring_ui_fixture_tests
    condition_authoring_ui_fixture_tests.cpp
)
target_link_libraries(cartographer_condition_authoring_ui_fixture_tests
    PRIVATE
        carto_application
        carto_assets
        carto_biological
        carto_condition_authoring
        carto_project
        carto_ui
)
carto_target(cartographer_condition_authoring_ui_fixture_tests)
# This integration fixture keeps several large authored-scene snapshots alive
# in one run. Windows' default 1 MiB stack can overflow before it completes.
if(MSVC)
    target_link_options(cartographer_condition_authoring_ui_fixture_tests PRIVATE /STACK:16777216)
elseif(MINGW)
    target_link_options(cartographer_condition_authoring_ui_fixture_tests PRIVATE -Wl,--stack,16777216)
endif()
add_test(
    NAME cartographer_condition_authoring_ui_fixture_tests
    COMMAND cartographer_condition_authoring_ui_fixture_tests
        "${CMAKE_CURRENT_BINARY_DIR}/condition-authoring-ui-fixtures"
)

add_executable(cartographer_condition_pickup_fixture_tests
    condition_pickup_fixture_tests.cpp
)
target_link_libraries(cartographer_condition_pickup_fixture_tests
    PRIVATE
        carto_application
        carto_assets
        carto_condition_authoring
        carto_geometry
        carto_io
        carto_kinematic
        carto_project
        carto_render
        carto_ui
)
carto_target(cartographer_condition_pickup_fixture_tests)
add_test(
    NAME cartographer_condition_pickup_fixture_tests
    COMMAND cartographer_condition_pickup_fixture_tests
        "${CMAKE_BINARY_DIR}/p"
)

add_executable(cartographer_production_decision_tests
    production_decision_tests.cpp
)
target_link_libraries(cartographer_production_decision_tests
    PRIVATE
        carto_production
)
carto_target(cartographer_production_decision_tests)
add_test(NAME cartographer_production_decision_tests
    COMMAND cartographer_production_decision_tests)

add_executable(cartographer_world_model_tests
    world_model_tests.cpp
)
target_link_libraries(cartographer_world_model_tests
    PRIVATE
        carto_world
        carto_project
        carto_journal
)
carto_target(cartographer_world_model_tests)
add_test(NAME cartographer_world_model_tests COMMAND cartographer_world_model_tests)

add_executable(cartographer_material_catalog_tests
    material_catalog_tests.cpp
)
target_link_libraries(cartographer_material_catalog_tests
    PRIVATE
        carto_geometry
        carto_project
        carto_journal
)
carto_target(cartographer_material_catalog_tests)
add_test(NAME cartographer_material_catalog_tests COMMAND cartographer_material_catalog_tests)

add_executable(cartographer_material_graph_tests
    material_graph_tests.cpp
)
target_link_libraries(cartographer_material_graph_tests
    PRIVATE
        carto_project
)
carto_target(cartographer_material_graph_tests)
add_test(NAME cartographer_material_graph_tests COMMAND cartographer_material_graph_tests)

add_executable(cartographer_presentation_catalog_tests
    presentation_catalog_tests.cpp
)
target_link_libraries(cartographer_presentation_catalog_tests
    PRIVATE
        carto_project
        carto_journal
)
carto_target(cartographer_presentation_catalog_tests)
add_test(NAME cartographer_presentation_catalog_tests COMMAND cartographer_presentation_catalog_tests)

add_executable(cartographer_curve_path_project_tests
    curve_path_project_tests.cpp
)
target_link_libraries(cartographer_curve_path_project_tests
    PRIVATE
        carto_project
        carto_journal
)
carto_target(cartographer_curve_path_project_tests)
add_test(NAME cartographer_curve_path_project_tests COMMAND cartographer_curve_path_project_tests)

add_executable(cartographer_road_source_tests
    road_source_tests.cpp
)
target_link_libraries(cartographer_road_source_tests
    PRIVATE
        carto_geometry
        carto_project
        carto_journal
)
carto_target(cartographer_road_source_tests)
add_test(NAME cartographer_road_source_tests COMMAND cartographer_road_source_tests)

add_executable(cartographer_procedural_sweep_tests
    procedural_sweep_tests.cpp
)
target_link_libraries(cartographer_procedural_sweep_tests PRIVATE carto_geometry)
carto_target(cartographer_procedural_sweep_tests)
add_test(NAME cartographer_procedural_sweep_tests COMMAND cartographer_procedural_sweep_tests)

add_executable(cartographer_private_runtime_client_tests
    private_runtime_client_tests.cpp
)
target_link_libraries(cartographer_private_runtime_client_tests PRIVATE
    carto_runtime_api
)
carto_target(cartographer_private_runtime_client_tests)
add_test(NAME cartographer_private_runtime_client_tests
    COMMAND cartographer_private_runtime_client_tests)

add_executable(cartographer_generated_gltf_import_tests
    generated_gltf_import_tests.cpp
)
target_link_libraries(cartographer_generated_gltf_import_tests PRIVATE carto_io)
carto_target(cartographer_generated_gltf_import_tests)
add_test(NAME cartographer_generated_gltf_import_tests
    COMMAND cartographer_generated_gltf_import_tests)

add_executable(cartographer_sign_geometry_tests
    sign_geometry_tests.cpp
)
target_link_libraries(cartographer_sign_geometry_tests PRIVATE carto_geometry)
carto_target(cartographer_sign_geometry_tests)
add_test(NAME cartographer_sign_geometry_tests COMMAND cartographer_sign_geometry_tests)

add_executable(cartographer_sign_text_project_tests
    sign_text_project_tests.cpp
)
target_link_libraries(cartographer_sign_text_project_tests
    PRIVATE
        carto_geometry
        carto_project
        carto_journal
)
carto_target(cartographer_sign_text_project_tests)
add_test(NAME cartographer_sign_text_project_tests
    COMMAND cartographer_sign_text_project_tests)

add_executable(cartographer_sweep_source_project_tests
    sweep_source_project_tests.cpp
)
target_link_libraries(cartographer_sweep_source_project_tests
    PRIVATE
        carto_geometry
        carto_project
        carto_journal
)
carto_target(cartographer_sweep_source_project_tests)
add_test(NAME cartographer_sweep_source_project_tests
    COMMAND cartographer_sweep_source_project_tests)

add_executable(cartographer_sweep_endpoint_tests
    sweep_endpoint_tests.cpp
)
target_link_libraries(cartographer_sweep_endpoint_tests
    PRIVATE
        carto_condition_authoring
)
carto_target(cartographer_sweep_endpoint_tests)
add_test(NAME cartographer_sweep_endpoint_tests COMMAND cartographer_sweep_endpoint_tests)

add_executable(cartographer_biological_project_tests
    biological_project_tests.cpp
)
target_link_libraries(cartographer_biological_project_tests
    PRIVATE
        carto_biological
        carto_project
        carto_journal
)
carto_target(cartographer_biological_project_tests)
add_test(NAME cartographer_biological_project_tests
    COMMAND cartographer_biological_project_tests)

add_executable(cartographer_biological_field_visualization_tests
    biological_field_visualization_tests.cpp
)
target_link_libraries(cartographer_biological_field_visualization_tests
    PRIVATE carto_biological)
carto_target(cartographer_biological_field_visualization_tests)
add_test(NAME cartographer_biological_field_visualization_tests
    COMMAND cartographer_biological_field_visualization_tests)

add_executable(cartographer_texture_channel_pack_tests
    texture_channel_pack_tests.cpp
)
target_link_libraries(cartographer_texture_channel_pack_tests PRIVATE carto_assets)
carto_target(cartographer_texture_channel_pack_tests)
add_test(NAME cartographer_texture_channel_pack_tests
    COMMAND cartographer_texture_channel_pack_tests)

add_executable(cartographer_texture_atlas_tests
    texture_atlas_tests.cpp
)
target_link_libraries(cartographer_texture_atlas_tests PRIVATE carto_assets)
carto_target(cartographer_texture_atlas_tests)
add_test(NAME cartographer_texture_atlas_tests
    COMMAND cartographer_texture_atlas_tests)

add_executable(cartographer_texture_paint_tests
    texture_paint_tests.cpp
)
target_link_libraries(cartographer_texture_paint_tests PRIVATE carto_assets)
carto_target(cartographer_texture_paint_tests)
add_test(NAME cartographer_texture_paint_tests
    COMMAND cartographer_texture_paint_tests)

add_executable(cartographer_asset_lock_tests
    asset_lock_tests.cpp
)
target_link_libraries(cartographer_asset_lock_tests PRIVATE carto_assets)
carto_target(cartographer_asset_lock_tests)
add_test(NAME cartographer_asset_lock_tests COMMAND cartographer_asset_lock_tests)

add_executable(cartographer_spatial_field_tests
    spatial_field_tests.cpp
)
target_link_libraries(cartographer_spatial_field_tests
    PRIVATE
        carto_spatial_field
        carto_project
        carto_journal
)
carto_target(cartographer_spatial_field_tests)
add_test(NAME cartographer_spatial_field_tests COMMAND cartographer_spatial_field_tests)

add_executable(cartographer_terrain_tests
    terrain_tests.cpp
)
target_link_libraries(cartographer_terrain_tests
    PRIVATE
        carto_terrain
)
carto_target(cartographer_terrain_tests)
add_test(NAME cartographer_terrain_tests COMMAND cartographer_terrain_tests)

set(_carto_package_consumer_vulkan_args)
if(CARTO_ENABLE_VULKAN AND NOT CARTO_VULKAN_SDK_ROOT STREQUAL "")
    list(APPEND _carto_package_consumer_vulkan_args
        "-DCARTO_VULKAN_ROOT=${CARTO_VULKAN_SDK_ROOT}")
endif()

add_test(
    NAME cartographer_package_consumer_tests
    COMMAND
        ${CMAKE_COMMAND}
        "-DCARTO_BINARY_DIR=${CMAKE_BINARY_DIR}"
        "-DCARTO_CONSUMER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/package_consumer"
        "-DCARTO_CONFIG=$<CONFIG>"
        "-DCARTO_BUILD_TYPE=${CMAKE_BUILD_TYPE}"
        "-DCARTO_GENERATOR=${CMAKE_GENERATOR}"
        "-DCARTO_GENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
        "-DCARTO_GENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}"
        "-DCARTO_CTEST_COMMAND=${CMAKE_CTEST_COMMAND}"
        ${_carto_package_consumer_vulkan_args}
        -P "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/RunPackageConsumer.cmake"
)
set_tests_properties(cartographer_package_consumer_tests PROPERTIES RUN_SERIAL TRUE)
unset(_carto_package_consumer_vulkan_args)

add_executable(cartographer_texture_source_tests
    texture_source_tests.cpp
)
target_link_libraries(cartographer_texture_source_tests
    PRIVATE
        carto_assets
)
carto_target(cartographer_texture_source_tests)
add_test(NAME cartographer_texture_source_tests COMMAND cartographer_texture_source_tests)
add_executable(cartographer_png_decode_tests png_decode_tests.cpp)
target_link_libraries(cartographer_png_decode_tests PRIVATE carto_assets)
carto_target(cartographer_png_decode_tests)
add_test(NAME cartographer_png_decode_tests COMMAND cartographer_png_decode_tests)

add_executable(cartographer_material_artifact_tests
    material_artifact_tests.cpp
)
target_link_libraries(cartographer_material_artifact_tests
    PRIVATE
        carto_production
)
carto_target(cartographer_material_artifact_tests)
add_test(NAME cartographer_material_artifact_tests COMMAND cartographer_material_artifact_tests)

add_executable(cartographer_bake_graph_tests
    bake_graph_tests.cpp
)
target_link_libraries(cartographer_bake_graph_tests
    PRIVATE
        carto_production
)
carto_target(cartographer_bake_graph_tests)
add_test(NAME cartographer_bake_graph_tests COMMAND cartographer_bake_graph_tests)

add_executable(cartographer_bake_tile_incremental_tests
    bake_tile_incremental_tests.cpp
)
target_link_libraries(cartographer_bake_tile_incremental_tests
    PRIVATE
        carto_production
)
carto_target(cartographer_bake_tile_incremental_tests)
add_test(NAME cartographer_bake_tile_incremental_tests
    COMMAND cartographer_bake_tile_incremental_tests)

add_executable(cartographer_bake_job_tests
    bake_job_tests.cpp
)
target_link_libraries(cartographer_bake_job_tests
    PRIVATE
        carto_production
)
carto_target(cartographer_bake_job_tests)
add_test(NAME cartographer_bake_job_tests COMMAND cartographer_bake_job_tests)

add_executable(cartographer_bake_ray_worker_tests
    bake_ray_worker_tests.cpp
)
target_link_libraries(cartographer_bake_ray_worker_tests
    PRIVATE
        carto_production
)
carto_target(cartographer_bake_ray_worker_tests)
add_test(NAME cartographer_bake_ray_worker_tests COMMAND cartographer_bake_ray_worker_tests)

add_executable(cartographer_lightmap_uv_tests
    lightmap_uv_tests.cpp
)
target_link_libraries(cartographer_lightmap_uv_tests
    PRIVATE
        carto_production
        carto_project
        carto_journal
)
carto_target(cartographer_lightmap_uv_tests)
add_test(NAME cartographer_lightmap_uv_tests COMMAND cartographer_lightmap_uv_tests)

add_executable(cartographer_uv_island_pack_tests
    uv_island_pack_tests.cpp
)
target_link_libraries(cartographer_uv_island_pack_tests
    PRIVATE
        carto_production
        carto_project
        carto_journal
)
carto_target(cartographer_uv_island_pack_tests)
add_test(NAME cartographer_uv_island_pack_tests COMMAND cartographer_uv_island_pack_tests)

add_executable(cartographer_garment_asset_tests
    garment_asset_tests.cpp
)
target_link_libraries(cartographer_garment_asset_tests
    PRIVATE
        carto_production
        carto_project
        carto_journal
)
carto_target(cartographer_garment_asset_tests)
add_test(NAME cartographer_garment_asset_tests COMMAND cartographer_garment_asset_tests)

if(TARGET cartographer_cli)
    add_executable(cartographer_cli_mesh_fixture
        cli_mesh_fixture.cpp
    )
    target_link_libraries(cartographer_cli_mesh_fixture
        PRIVATE
            carto_attributes
            carto_project
            carto_journal
    )
    carto_target(cartographer_cli_mesh_fixture)
    add_dependencies(cartographer_cli_mesh_fixture cartographer_cli)
    add_test(
        NAME cartographer_gltf_glb_cli_export_tests
        COMMAND
            ${CMAKE_COMMAND}
            "-DCARTO_CLI=$<TARGET_FILE:cartographer_cli>"
            "-DCARTO_FIXTURE=$<TARGET_FILE:cartographer_cli_mesh_fixture>"
            "-DCARTO_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/run_gltf_cli_export_tests.cmake"
    )
    set_tests_properties(cartographer_gltf_glb_cli_export_tests PROPERTIES RUN_SERIAL TRUE)
    add_test(
        NAME cartographer_ao_cli_tests
        COMMAND
            ${CMAKE_COMMAND}
            "-DCARTO_CLI=$<TARGET_FILE:cartographer_cli>"
            "-DCARTO_FIXTURE=$<TARGET_FILE:cartographer_cli_mesh_fixture>"
            "-DCARTO_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}"
            "-DCARTO_ENABLE_D3D12=OFF"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/run_ao_cli_tests.cmake"
    )
    set_tests_properties(cartographer_ao_cli_tests PROPERTIES RUN_SERIAL TRUE)
    add_test(
        NAME cartographer_bake_normal_cli_tests
        COMMAND
            ${CMAKE_COMMAND}
            "-DCARTO_CLI=$<TARGET_FILE:cartographer_cli>"
            "-DCARTO_FIXTURE=$<TARGET_FILE:cartographer_cli_mesh_fixture>"
            "-DCARTO_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}"
            "-DCARTO_ENABLE_D3D12=OFF"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/run_bake_normal_cli_tests.cmake"
    )
    set_tests_properties(cartographer_bake_normal_cli_tests PROPERTIES RUN_SERIAL TRUE)
    # Keep CPU CLI acceptance runnable independently of native GPU admission.
    # D3D12 builds retain the complete GPU/parity paths as separate tests.
    if(CARTO_ENABLE_D3D12)
        foreach(bake_suite IN ITEMS ao bake_normal)
            add_test(NAME cartographer_${bake_suite}_d3d12_cli_tests
                COMMAND ${CMAKE_COMMAND}
                    "-DCARTO_CLI=$<TARGET_FILE:cartographer_cli>"
                    "-DCARTO_FIXTURE=$<TARGET_FILE:cartographer_cli_mesh_fixture>"
                    "-DCARTO_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}"
                    "-DCARTO_ENABLE_D3D12=ON"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/run_${bake_suite}_cli_tests.cmake")
            set_tests_properties(cartographer_${bake_suite}_d3d12_cli_tests
                PROPERTIES RUN_SERIAL TRUE LABELS "GPU")
        endforeach()
    endif()
    add_test(NAME cartographer_preparation_cli_tests
        COMMAND ${CMAKE_COMMAND}
            "-DCARTO_CLI=$<TARGET_FILE:cartographer_cli>"
            "-DCARTO_FIXTURE=$<TARGET_FILE:cartographer_cli_mesh_fixture>"
            "-DCARTO_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/run_preparation_cli_tests.cmake")
    set_tests_properties(cartographer_preparation_cli_tests PROPERTIES RUN_SERIAL TRUE)
    add_test(NAME cartographer_mesh_cli_import_tests
        COMMAND ${CMAKE_COMMAND}
            "-DCARTO_CLI=$<TARGET_FILE:cartographer_cli>"
            "-DCARTO_FIXTURE=$<TARGET_FILE:cartographer_cli_mesh_fixture>"
            "-DCARTO_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/run_mesh_cli_import_tests.cmake")
    set_tests_properties(cartographer_mesh_cli_import_tests PROPERTIES RUN_SERIAL TRUE)
endif()

add_executable(cartographer_lookdev_draw_package_tests
    lookdev_draw_package_tests.cpp
)
target_link_libraries(cartographer_lookdev_draw_package_tests
    PRIVATE
        carto_production
)
carto_target(cartographer_lookdev_draw_package_tests)
add_test(NAME cartographer_lookdev_draw_package_tests
    COMMAND cartographer_lookdev_draw_package_tests)

add_executable(cartographer_prepared_scene_tests
    prepared_scene_tests.cpp
)
target_link_libraries(cartographer_prepared_scene_tests
    PRIVATE
        carto_production
        carto_journal
)
carto_target(cartographer_prepared_scene_tests)
add_test(NAME cartographer_prepared_scene_tests COMMAND cartographer_prepared_scene_tests)

add_executable(cartographer_preparation_scope_tests
    preparation_scope_tests.cpp
)
target_link_libraries(cartographer_preparation_scope_tests
    PRIVATE
        carto_production
        carto_journal
)
carto_target(cartographer_preparation_scope_tests)
add_test(NAME cartographer_preparation_scope_tests COMMAND cartographer_preparation_scope_tests)

add_executable(cartographer_prepared_publication_tests
    prepared_publication_tests.cpp
)
target_link_libraries(cartographer_prepared_publication_tests
    PRIVATE
        carto_production
)
carto_target(cartographer_prepared_publication_tests)
add_test(NAME cartographer_prepared_publication_tests
    COMMAND cartographer_prepared_publication_tests)

add_executable(cartographer_prepared_publication_compatibility_tests
    prepared_publication_compatibility_tests.cpp
)
target_link_libraries(cartographer_prepared_publication_compatibility_tests
    PRIVATE
        carto_production
)
carto_target(cartographer_prepared_publication_compatibility_tests)
add_test(
    NAME cartographer_prepared_publication_compatibility_tests
    COMMAND cartographer_prepared_publication_compatibility_tests
        ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cartographer-destination-prepared-v1
)

add_executable(cartographer_preparation_operation_tests
    preparation_operation_tests.cpp
)
target_link_libraries(cartographer_preparation_operation_tests
    PRIVATE
        carto_production
        carto_journal
)
carto_target(cartographer_preparation_operation_tests)
add_test(NAME cartographer_preparation_operation_tests
    COMMAND cartographer_preparation_operation_tests)

add_executable(cartographer_preparation_job_tests
    preparation_job_tests.cpp
)
target_link_libraries(cartographer_preparation_job_tests
    PRIVATE
        carto_production
)
carto_target(cartographer_preparation_job_tests)
add_test(NAME cartographer_preparation_job_tests
    COMMAND cartographer_preparation_job_tests)

add_executable(cartographer_web_geometry_tests
    web_geometry_tests.cpp
)
target_link_libraries(cartographer_web_geometry_tests
    PRIVATE
        carto_web_geometry_compile
        carto_web_geometry_core
        carto_web_geometry_evaluation
        carto_web_geometry_package
        carto_eval
        carto_attributes
        carto_geometry
)
carto_target(cartographer_web_geometry_tests)
add_test(NAME cartographer_web_geometry_tests COMMAND cartographer_web_geometry_tests)

add_executable(cartographer_surface_closure_tests
    surface_closure_tests.cpp
)
target_link_libraries(cartographer_surface_closure_tests
    PRIVATE
        carto_surface_core
        carto_geometry
)
carto_target(cartographer_surface_closure_tests)
add_test(NAME cartographer_surface_closure_tests COMMAND cartographer_surface_closure_tests)

add_executable(cartographer_surface_material_policy_tests
    surface_material_policy_tests.cpp
)
target_link_libraries(cartographer_surface_material_policy_tests
    PRIVATE
        carto_project
        carto_surface_core
)
carto_target(cartographer_surface_material_policy_tests)
add_test(NAME cartographer_surface_material_policy_tests
    COMMAND cartographer_surface_material_policy_tests)

add_executable(cartographer_surface_policy_admission_tests
    surface_policy_admission_tests.cpp
)
target_link_libraries(cartographer_surface_policy_admission_tests
    PRIVATE
        carto_project
        carto_surface_core
)
carto_target(cartographer_surface_policy_admission_tests)
add_test(NAME cartographer_surface_policy_admission_tests
    COMMAND cartographer_surface_policy_admission_tests)

add_executable(cartographer_surface_fidelity_package_json_tests
    surface_fidelity_package_json_tests.cpp
)
target_link_libraries(cartographer_surface_fidelity_package_json_tests
    PRIVATE
        carto_surface_core
        carto_geometry
)
carto_target(cartographer_surface_fidelity_package_json_tests)
add_test(NAME cartographer_surface_fidelity_package_json_tests
    COMMAND cartographer_surface_fidelity_package_json_tests)

add_executable(cartographer_surface_workflow_tests
    surface_workflow_tests.cpp
)
target_link_libraries(cartographer_surface_workflow_tests
    PRIVATE
        carto_surface_core
)
carto_target(cartographer_surface_workflow_tests)
add_test(NAME cartographer_surface_workflow_tests COMMAND cartographer_surface_workflow_tests)

add_executable(cartographer_surface_spectrum_tests
    surface_spectrum_tests.cpp
)
target_link_libraries(cartographer_surface_spectrum_tests
    PRIVATE
        carto_surface_core
        carto_geometry
)
carto_target(cartographer_surface_spectrum_tests)
add_test(NAME cartographer_surface_spectrum_tests COMMAND cartographer_surface_spectrum_tests)

add_executable(cartographer_surface_distribution_tests
    surface_distribution_tests.cpp
)
target_link_libraries(cartographer_surface_distribution_tests
    PRIVATE
        carto_surface_core
)
carto_target(cartographer_surface_distribution_tests)
add_test(NAME cartographer_surface_distribution_tests COMMAND cartographer_surface_distribution_tests)

add_executable(cartographer_surface_qem_tests
    surface_qem_tests.cpp
)
target_link_libraries(cartographer_surface_qem_tests
    PRIVATE
        carto_surface_core
        carto_geometry
)
carto_target(cartographer_surface_qem_tests)
add_test(NAME cartographer_surface_qem_tests COMMAND cartographer_surface_qem_tests)

add_executable(cartographer_surface_normal_closure_tests
    surface_normal_closure_tests.cpp
)
target_link_libraries(cartographer_surface_normal_closure_tests
    PRIVATE
        carto_surface_core
        carto_geometry
)
carto_target(cartographer_surface_normal_closure_tests)
add_test(NAME cartographer_surface_normal_closure_tests COMMAND cartographer_surface_normal_closure_tests)

add_executable(cartographer_surface_visibility_closure_tests
    surface_visibility_closure_tests.cpp
)
target_link_libraries(cartographer_surface_visibility_closure_tests
    PRIVATE
        carto_surface_core
        carto_geometry
)
carto_target(cartographer_surface_visibility_closure_tests)
add_test(NAME cartographer_surface_visibility_closure_tests COMMAND cartographer_surface_visibility_closure_tests)

if(CARTO_BUILD_DEVICE_CPU)
    add_executable(cartographer_device_tests
        device_tests.cpp
    )
    target_link_libraries(cartographer_device_tests
        PRIVATE
            carto_device_cpu
            carto_device
            carto_device_ir
            carto_gpu
    )
    carto_target(cartographer_device_tests)
    add_test(NAME cartographer_device_tests COMMAND cartographer_device_tests)
endif()

if(CARTO_ENABLE_D3D12)
    # Camera/request integration only: this suite never creates a GPU device.
    add_executable(cartographer_desktop_scene_preview_camera_tests
        desktop_scene_preview_camera_tests.cpp)
    target_include_directories(cartographer_desktop_scene_preview_camera_tests
        PRIVATE "${PROJECT_SOURCE_DIR}/apps/desktop")
    target_link_libraries(cartographer_desktop_scene_preview_camera_tests
        PRIVATE carto_d3d12_scene carto_application)
    carto_target(cartographer_desktop_scene_preview_camera_tests)
    add_test(NAME cartographer_desktop_scene_preview_camera_tests
        COMMAND cartographer_desktop_scene_preview_camera_tests)

    add_executable(cartographer_d3d12_compiler_pair_tests d3d12_compiler_pair_tests.cpp)
    target_link_libraries(cartographer_d3d12_compiler_pair_tests PRIVATE carto_d3d12)
    carto_target(cartographer_d3d12_compiler_pair_tests)
    add_test(NAME cartographer_d3d12_compiler_pair_tests COMMAND cartographer_d3d12_compiler_pair_tests)
    set_tests_properties(cartographer_d3d12_compiler_pair_tests PROPERTIES SKIP_RETURN_CODE 77)

    add_executable(cartographer_d3d12_unsignaled_execution_tests
        d3d12_unsignaled_execution_tests.cpp)
    target_link_libraries(cartographer_d3d12_unsignaled_execution_tests PRIVATE carto_d3d12)
    carto_target(cartographer_d3d12_unsignaled_execution_tests)
    add_test(NAME cartographer_d3d12_unsignaled_execution_tests
        COMMAND cartographer_d3d12_unsignaled_execution_tests)
    add_executable(cartographer_d3d12_try_submit_contract_tests
        d3d12_try_submit_contract_tests.cpp)
    target_link_libraries(cartographer_d3d12_try_submit_contract_tests PRIVATE carto_d3d12)
    carto_target(cartographer_d3d12_try_submit_contract_tests)
    add_test(NAME cartographer_d3d12_try_submit_contract_tests
        COMMAND cartographer_d3d12_try_submit_contract_tests)
    add_executable(cartographer_d3d12_fence_timeout_integration_tests
        d3d12_fence_timeout_integration_tests.cpp)
    target_link_libraries(cartographer_d3d12_fence_timeout_integration_tests PRIVATE carto_d3d12)
    carto_target(cartographer_d3d12_fence_timeout_integration_tests)
    add_test(NAME cartographer_d3d12_fence_timeout_integration_tests
        COMMAND cartographer_d3d12_fence_timeout_integration_tests)
    set_tests_properties(cartographer_d3d12_fence_timeout_integration_tests PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(cartographer_d3d12_shell_quarantine_tests d3d12_shell_quarantine_tests.cpp)
    file(GLOB _carto_shell_test_includes LIST_DIRECTORIES true
        "${PROJECT_SOURCE_DIR}/libs/*/include" "${PROJECT_SOURCE_DIR}/libs/*/*/include")
    target_include_directories(cartographer_d3d12_shell_quarantine_tests PRIVATE
        ${_carto_shell_test_includes} "${PROJECT_SOURCE_DIR}/third_party/imgui")
    target_link_libraries(cartographer_d3d12_shell_quarantine_tests PRIVATE carto_d3d12)
    carto_target(cartographer_d3d12_shell_quarantine_tests)
    add_test(NAME cartographer_d3d12_shell_quarantine_tests COMMAND cartographer_d3d12_shell_quarantine_tests)
    set_tests_properties(cartographer_d3d12_shell_quarantine_tests PROPERTIES SKIP_RETURN_CODE 77)
    add_library(carto_imgui_dx12_convergence_test_backend STATIC
        "${PROJECT_SOURCE_DIR}/third_party/imgui/imgui.cpp"
        "${PROJECT_SOURCE_DIR}/third_party/imgui/imgui_draw.cpp"
        "${PROJECT_SOURCE_DIR}/third_party/imgui/imgui_tables.cpp"
        "${PROJECT_SOURCE_DIR}/third_party/imgui/imgui_widgets.cpp"
        "${PROJECT_SOURCE_DIR}/third_party/imgui/backends/imgui_impl_dx12.cpp")
    target_include_directories(carto_imgui_dx12_convergence_test_backend PUBLIC
        "${PROJECT_SOURCE_DIR}/third_party/imgui" "${PROJECT_SOURCE_DIR}/libs/d3d12/include")
    target_compile_definitions(carto_imgui_dx12_convergence_test_backend PRIVATE CARTO_IMGUI_DX12_TESTING=1)
    if(NOT MSVC)
        target_compile_options(carto_imgui_dx12_convergence_test_backend PRIVATE -w)
    endif()
    target_link_libraries(carto_imgui_dx12_convergence_test_backend PUBLIC d3d12 dxgi d3dcompiler)
    add_executable(cartographer_d3d12_imgui_texture_retirement_tests d3d12_imgui_texture_retirement_tests.cpp)
    target_link_libraries(cartographer_d3d12_imgui_texture_retirement_tests PRIVATE
        carto_d3d12 carto_imgui_dx12_convergence_test_backend)
    carto_target(cartographer_d3d12_imgui_texture_retirement_tests)
    add_test(NAME cartographer_d3d12_imgui_texture_retirement_tests COMMAND cartographer_d3d12_imgui_texture_retirement_tests)
    set_tests_properties(cartographer_d3d12_imgui_texture_retirement_tests PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME cartographer_d3d12_imgui_window_wait_tests COMMAND cartographer_d3d12_imgui_texture_retirement_tests window)
    add_test(NAME cartographer_d3d12_imgui_presentation_guard_tests COMMAND cartographer_d3d12_imgui_texture_retirement_tests presentation)
    add_test(NAME cartographer_d3d12_imgui_platform_shutdown_tests COMMAND cartographer_d3d12_imgui_texture_retirement_tests platform)
    set_tests_properties(cartographer_d3d12_imgui_window_wait_tests cartographer_d3d12_imgui_presentation_guard_tests cartographer_d3d12_imgui_platform_shutdown_tests PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(cartographer_authoring_two_sided_tests authoring_two_sided_tests.cpp)
    target_link_libraries(cartographer_authoring_two_sided_tests PRIVATE carto_d3d12_viewport)
    carto_target(cartographer_authoring_two_sided_tests)
    add_test(NAME cartographer_authoring_two_sided_tests COMMAND cartographer_authoring_two_sided_tests)

    add_executable(cartographer_d3d12_readback_worker_tests
        d3d12_readback_worker_tests.cpp)
    target_link_libraries(cartographer_d3d12_readback_worker_tests PRIVATE carto_d3d12_viewport carto_ui)
    carto_target(cartographer_d3d12_readback_worker_tests)
    add_test(NAME cartographer_d3d12_readback_worker_tests
        COMMAND cartographer_d3d12_readback_worker_tests)
    add_test(NAME cartographer_d3d12_resident_worker_tests
        COMMAND cartographer_d3d12_readback_worker_tests resident)
    set_tests_properties(cartographer_d3d12_resident_worker_tests PROPERTIES SKIP_RETURN_CODE 77)

    add_executable(cartographer_d3d12_render_graph_dispatch_tests
        d3d12_render_graph_dispatch_tests.cpp)
    target_link_libraries(cartographer_d3d12_render_graph_dispatch_tests
        PRIVATE carto_d3d12 carto_d3d12_bake)
    carto_target(cartographer_d3d12_render_graph_dispatch_tests)
    add_test(NAME cartographer_d3d12_render_graph_dispatch_tests
        COMMAND cartographer_d3d12_render_graph_dispatch_tests)

    add_executable(cartographer_d3d12_scene_renderer_tests d3d12_scene_renderer_tests.cpp)
    target_link_libraries(cartographer_d3d12_scene_renderer_tests PRIVATE carto_d3d12_scene)
    target_compile_definitions(cartographer_d3d12_scene_renderer_tests PRIVATE
        CARTO_D3D12_SHADER_DIR="${PROJECT_SOURCE_DIR}/libs/d3d12/shaders")
    carto_target(cartographer_d3d12_scene_renderer_tests)
    add_test(NAME cartographer_d3d12_scene_renderer_tests COMMAND cartographer_d3d12_scene_renderer_tests)
    add_test(NAME cartographer_correlated_smith_installed_tests COMMAND "${CMAKE_COMMAND}"
        "-DFIXTURE=$<TARGET_FILE:cartographer_d3d12_scene_renderer_tests>"
        "-DBUILD_DIR=${CMAKE_BINARY_DIR}"
        "-DCONFIG=$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/run_correlated_smith_installed_tests.cmake")
    set_tests_properties(cartographer_correlated_smith_installed_tests PROPERTIES RUN_SERIAL TRUE)
    # Focused material gates remain separate from full scene acceptance.
    add_test(NAME cartographer_d3d12_material_opacity_tests
        COMMAND cartographer_d3d12_scene_renderer_tests --graph-opacity-only)
    add_test(NAME cartographer_d3d12_material_sheen_tests
        COMMAND cartographer_d3d12_scene_renderer_tests --graph-sheen-only)
    add_test(NAME cartographer_d3d12_material_anisotropy_tests
        COMMAND cartographer_d3d12_scene_renderer_tests --graph-anisotropy-only)
    add_test(NAME cartographer_d3d12_material_gpu_tests
        COMMAND cartographer_d3d12_scene_renderer_tests --material-gpu-only)
    set_tests_properties(cartographer_d3d12_material_gpu_tests PROPERTIES RUN_SERIAL TRUE)

    if(TARGET cartographer_scene_render)
        add_test(NAME cartographer_scene_render_cli_tests COMMAND "${CMAKE_COMMAND}"
            "-DFIXTURE=$<TARGET_FILE:cartographer_d3d12_scene_renderer_tests>"
            "-DRENDER=$<TARGET_FILE:cartographer_scene_render>"
            "-DSHADERS=${PROJECT_SOURCE_DIR}/libs/d3d12/shaders"
            "-DOUTPUT_ROOT=${CMAKE_BINARY_DIR}/scene-render-acceptance"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/run_scene_render_cli_tests.cmake")
    endif()

    add_executable(cartographer_d3d12_tests
        d3d12_tests.cpp
    )
    target_link_libraries(cartographer_d3d12_tests
        PRIVATE
            carto_d3d12
            carto_d3d12_bake
            carto_device
            carto_device_ir
            carto_gpu
    )
    target_compile_definitions(cartographer_d3d12_tests
        PRIVATE
            CARTO_D3D12_SHADER_DIR="${CMAKE_CURRENT_LIST_DIR}/../libs/d3d12/shaders"
    )
    if(WIN32)
        target_link_libraries(cartographer_d3d12_tests PRIVATE user32)
    endif()
    carto_target(cartographer_d3d12_tests)
    add_test(NAME cartographer_d3d12_tests COMMAND cartographer_d3d12_tests)

    add_executable(cartographer_d3d12_viewport_input_tests
        d3d12_viewport_input_tests.cpp
    )
    target_include_directories(cartographer_d3d12_viewport_input_tests
        PRIVATE "${PROJECT_SOURCE_DIR}/libs/d3d12/include")
    carto_target(cartographer_d3d12_viewport_input_tests)
    add_test(NAME cartographer_d3d12_viewport_input_tests
        COMMAND cartographer_d3d12_viewport_input_tests)

    add_executable(cartographer_web_geometry_overlay_d3d12_tests
        web_geometry_overlay_d3d12_tests.cpp
    )
    target_link_libraries(cartographer_web_geometry_overlay_d3d12_tests
        PRIVATE
            carto_d3d12
            carto_render
            carto_device
            carto_device_ir
            carto_gpu
            carto_web_geometry_compile
            carto_web_geometry_core
            carto_web_geometry_package
            carto_attributes
            carto_geometry
    )
    target_compile_definitions(cartographer_web_geometry_overlay_d3d12_tests
        PRIVATE
            CARTO_VISUAL_BASELINE_DIR="${CMAKE_CURRENT_LIST_DIR}/visual_baselines"
    )
    carto_target(cartographer_web_geometry_overlay_d3d12_tests)
    add_test(NAME cartographer_web_geometry_overlay_d3d12_tests
        COMMAND cartographer_web_geometry_overlay_d3d12_tests)
endif()

add_executable(cartographer_storage_journal_tests
    storage_journal_tests.cpp
)

# Test-only I/O facade compiles the real journal implementation; no production
# fault hook or duplicate journal object is linked into this executable.
add_executable(cartographer_journal_io_uncertainty_tests journal_io_uncertainty_tests.cpp)
target_include_directories(cartographer_journal_io_uncertainty_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/libs/journal/src ${PROJECT_SOURCE_DIR}/libs/journal/include)
target_link_libraries(cartographer_journal_io_uncertainty_tests PRIVATE carto_assets)
carto_target(cartographer_journal_io_uncertainty_tests)
add_test(NAME cartographer_journal_io_uncertainty_tests
    COMMAND cartographer_journal_io_uncertainty_tests)
set_tests_properties(cartographer_journal_io_uncertainty_tests PROPERTIES TIMEOUT 60)


add_executable(cartographer_sdk_tests
    sdk_tests.cpp
)

add_executable(cartographer_sdk_c_smoke
    sdk_c_smoke.c
)

set_target_properties(cartographer_sdk_c_smoke PROPERTIES LINKER_LANGUAGE CXX)

add_executable(cartographer_provider_plugin_tests
    provider_plugin_tests.cpp
)

add_executable(cartographer_plugin_package_tests
    plugin_package_tests.cpp
)

target_link_libraries(cartographer_plugin_package_tests
    PRIVATE
        carto_plugin_package
)
target_include_directories(cartographer_plugin_package_tests
    PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}/../libs/plugin_package/src
)
carto_target(cartographer_plugin_package_tests)
add_test(NAME cartographer_plugin_package_tests COMMAND cartographer_plugin_package_tests)

add_executable(cartographer_ui_tests
    ui_tests.cpp
)

add_executable(cartographer_viewport_interaction_tests
    viewport_interaction_tests.cpp
)

add_executable(cartographer_observation_tests
    observation_tests.cpp
)
target_link_libraries(cartographer_observation_tests
    PRIVATE
        carto_editor
)
carto_target(cartographer_observation_tests)
add_test(NAME cartographer_observation_tests COMMAND cartographer_observation_tests)

add_executable(cartographer_public_api_tests
    public_api_tests.cpp
)

add_executable(cartographer_public_boundary_tests
    public_boundary_tests.cpp
)
target_link_libraries(cartographer_public_boundary_tests
    PRIVATE
        carto_production
)
carto_target(cartographer_public_boundary_tests)
add_test(NAME cartographer_public_boundary_tests COMMAND cartographer_public_boundary_tests)

add_executable(cartographer_preview_transaction_tests
    preview_transaction_tests.cpp
)

add_executable(cartographer_ai_tests
    ai_tests.cpp
)

add_executable(cartographer_topology_edit_tests
    topology_edit_tests.cpp
)

add_executable(cartographer_scientific_tests
    scientific_model_tests.cpp
)

target_link_libraries(cartographer_scientific_tests
    PRIVATE
        carto_scientific
        carto_project
        carto_journal
)

carto_target(cartographer_scientific_tests)
add_test(NAME cartographer_scientific_tests COMMAND cartographer_scientific_tests)


target_link_libraries(cartographer_tests
    PRIVATE
        carto_core
        carto_scene
        carto_geometry
        carto_project
        carto_editor
        carto_render
        carto_application
        carto_io
)

carto_target(cartographer_tests)
add_test(NAME cartographer_tests COMMAND cartographer_tests)
target_link_libraries(cartographer_application_tests
    PRIVATE
        carto_application
        carto_journal
        carto_mesh_attributes
)

carto_target(cartographer_application_tests)
add_test(NAME cartographer_application_tests COMMAND cartographer_application_tests)

target_link_libraries(cartographer_render_architecture_tests
    PRIVATE
        carto_core
        carto_assets
        carto_gpu
        carto_render
        carto_render_graph
)

carto_target(cartographer_render_architecture_tests)
add_test(NAME cartographer_render_architecture_tests COMMAND cartographer_render_architecture_tests)

add_executable(cartographer_gltf_geometry_parity_tests gltf_geometry_parity_tests.cpp)
target_link_libraries(cartographer_gltf_geometry_parity_tests PRIVATE carto_io carto_editor carto_production)
carto_target(cartographer_gltf_geometry_parity_tests)
add_test(NAME cartographer_gltf_geometry_parity_tests COMMAND cartographer_gltf_geometry_parity_tests)

add_executable(cartographer_uv_material_contract_tests
    uv_material_contract_tests.cpp
)
target_link_libraries(cartographer_uv_material_contract_tests
    PRIVATE
        carto_attributes
        carto_geometry
        carto_io
        carto_project
        carto_production
        carto_render
)
carto_target(cartographer_uv_material_contract_tests)
add_test(NAME cartographer_uv_material_contract_tests COMMAND cartographer_uv_material_contract_tests)

if(CARTO_ENABLE_VULKAN)
    add_executable(cartographer_vulkan_runtime_tests
        vulkan_runtime_tests.cpp
    )
    target_link_libraries(cartographer_vulkan_runtime_tests PRIVATE carto_vulkan)
    carto_target(cartographer_vulkan_runtime_tests)
    add_test(NAME cartographer_vulkan_runtime_tests COMMAND cartographer_vulkan_runtime_tests)
endif()

target_link_libraries(cartographer_storage_journal_tests
    PRIVATE
        carto_core
        carto_assets
        carto_journal
        carto_project
        carto_eval
)

carto_target(cartographer_storage_journal_tests)
add_test(NAME cartographer_storage_journal_tests COMMAND cartographer_storage_journal_tests)

target_link_libraries(cartographer_sdk_tests
    PRIVATE
        carto_sdk
)

carto_target(cartographer_sdk_tests)
add_test(NAME cartographer_sdk_tests COMMAND cartographer_sdk_tests)

target_link_libraries(cartographer_sdk_c_smoke
    PRIVATE
        carto_sdk
)

add_test(NAME cartographer_sdk_c_smoke COMMAND cartographer_sdk_c_smoke)

target_link_libraries(cartographer_provider_plugin_tests
    PRIVATE
        carto_core
        carto_io
        carto_providers
        carto_plugin_protocol
)

carto_target(cartographer_provider_plugin_tests)
if(WIN32)
    add_executable(cartographer_provider_process_child
        provider_process_child.c
    )
    set_target_properties(cartographer_provider_process_child PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
    )
    add_dependencies(cartographer_provider_plugin_tests
        cartographer_provider_process_child
    )
    add_test(NAME cartographer_provider_plugin_tests
        COMMAND cartographer_provider_plugin_tests
            $<TARGET_FILE:cartographer_provider_process_child>
    )
else()
    add_test(NAME cartographer_provider_plugin_tests COMMAND cartographer_provider_plugin_tests)
endif()

target_link_libraries(cartographer_ui_tests
    PRIVATE
        carto_application
        carto_ui
        carto_runtime_api
)

carto_target(cartographer_ui_tests)
add_test(NAME cartographer_ui_tests COMMAND cartographer_ui_tests)

add_executable(cartographer_desktop_file_picker_rules_tests desktop_file_picker_rules_tests.cpp)
if(WIN32)
    target_link_libraries(cartographer_desktop_file_picker_rules_tests PRIVATE shlwapi)
endif()
carto_target(cartographer_desktop_file_picker_rules_tests)
add_test(NAME cartographer_desktop_file_picker_rules_tests COMMAND cartographer_desktop_file_picker_rules_tests)

add_executable(cartographer_desktop_rendered_pick_tests desktop_rendered_pick_tests.cpp)
target_include_directories(cartographer_desktop_rendered_pick_tests
    PRIVATE ${PROJECT_SOURCE_DIR}/apps/desktop
)
carto_target(cartographer_desktop_rendered_pick_tests)
add_test(NAME cartographer_desktop_rendered_pick_tests
    COMMAND cartographer_desktop_rendered_pick_tests)

add_executable(cartographer_desktop_viewshed_tests desktop_viewshed_tests.cpp)
target_include_directories(cartographer_desktop_viewshed_tests
    PRIVATE ${PROJECT_SOURCE_DIR}/apps/desktop
)
target_link_libraries(cartographer_desktop_viewshed_tests
    PRIVATE carto_application
)
carto_target(cartographer_desktop_viewshed_tests)
add_test(NAME cartographer_desktop_viewshed_tests
    COMMAND cartographer_desktop_viewshed_tests)

add_executable(cartographer_desktop_viewport_view_tests
    desktop_viewport_view_tests.cpp
)
target_include_directories(cartographer_desktop_viewport_view_tests
    PRIVATE ${PROJECT_SOURCE_DIR}/apps/desktop
)
target_link_libraries(cartographer_desktop_viewport_view_tests
    PRIVATE
        carto_core
        carto_editor
        carto_geometry
)
carto_target(cartographer_desktop_viewport_view_tests)
add_test(NAME cartographer_desktop_viewport_view_tests
    COMMAND cartographer_desktop_viewport_view_tests)

add_executable(cartographer_desktop_sweep_source_tests
    desktop_sweep_source_tests.cpp
)
target_include_directories(cartographer_desktop_sweep_source_tests
    PRIVATE ${PROJECT_SOURCE_DIR}/apps/desktop
)
target_link_libraries(cartographer_desktop_sweep_source_tests
    PRIVATE carto_geometry
)
carto_target(cartographer_desktop_sweep_source_tests)
add_test(NAME cartographer_desktop_sweep_source_tests
    COMMAND cartographer_desktop_sweep_source_tests)

if(TARGET carto_imgui)
    add_executable(cartographer_reference_image_decoder_tests
        reference_image_decoder_tests.cpp
        ${PROJECT_SOURCE_DIR}/apps/desktop/reference_image_decoder.cpp
    )
    target_include_directories(cartographer_reference_image_decoder_tests
        PRIVATE ${PROJECT_SOURCE_DIR}/apps/desktop
    )
    target_link_libraries(cartographer_reference_image_decoder_tests
        PRIVATE carto_assets windowscodecs ole32
    )
    carto_target(cartographer_reference_image_decoder_tests)
    add_test(NAME cartographer_reference_image_decoder_tests
        COMMAND cartographer_reference_image_decoder_tests)

    add_executable(cartographer_desktop_style_tests desktop_style_tests.cpp)
    target_link_libraries(cartographer_desktop_style_tests PRIVATE carto_imgui carto_ui)
    carto_target(cartographer_desktop_style_tests)
    add_test(NAME cartographer_desktop_style_tests COMMAND cartographer_desktop_style_tests)

    add_executable(cartographer_desktop_chrome_tests desktop_chrome_tests.cpp)
    target_link_libraries(cartographer_desktop_chrome_tests PRIVATE carto_imgui carto_ui)
    carto_target(cartographer_desktop_chrome_tests)
    add_test(NAME cartographer_desktop_chrome_tests COMMAND cartographer_desktop_chrome_tests)

    add_executable(cartographer_desktop_rendered_preview_tests desktop_rendered_preview_tests.cpp)
    target_link_libraries(cartographer_desktop_rendered_preview_tests PRIVATE carto_imgui)
    carto_target(cartographer_desktop_rendered_preview_tests)
    add_test(NAME cartographer_desktop_rendered_preview_tests COMMAND cartographer_desktop_rendered_preview_tests)

    add_executable(cartographer_desktop_preview_sampling_tests desktop_preview_sampling_tests.cpp)
    target_link_libraries(cartographer_desktop_preview_sampling_tests PRIVATE carto_imgui carto_production)
    if(TARGET carto_d3d12_viewport)
        target_link_libraries(cartographer_desktop_preview_sampling_tests PRIVATE carto_d3d12_viewport)
        target_compile_definitions(cartographer_desktop_preview_sampling_tests PRIVATE CARTO_PREVIEW_SAMPLING_GPU=1)
    endif()
    carto_target(cartographer_desktop_preview_sampling_tests)
    add_test(NAME cartographer_desktop_preview_sampling_tests COMMAND cartographer_desktop_preview_sampling_tests)

    add_executable(cartographer_desktop_browser_tests desktop_browser_tests.cpp)
    target_link_libraries(cartographer_desktop_browser_tests PRIVATE carto_imgui carto_ui)
    carto_target(cartographer_desktop_browser_tests)
    add_test(NAME cartographer_desktop_browser_tests COMMAND cartographer_desktop_browser_tests)

    add_executable(cartographer_desktop_workbench_input_tests
        desktop_workbench_input_tests.cpp
    )
    target_link_libraries(cartographer_desktop_workbench_input_tests
        PRIVATE
            carto_imgui
            carto_ui
    )
    carto_target(cartographer_desktop_workbench_input_tests)
    add_test(NAME cartographer_desktop_workbench_input_tests
        COMMAND cartographer_desktop_workbench_input_tests)

endif()

target_link_libraries(cartographer_viewport_interaction_tests
    PRIVATE
        carto_editor
)
carto_target(cartographer_viewport_interaction_tests)
add_test(NAME cartographer_viewport_interaction_tests
    COMMAND cartographer_viewport_interaction_tests)

add_executable(cartographer_editor_camera_tests
    editor_camera_tests.cpp
)
target_link_libraries(cartographer_editor_camera_tests
    PRIVATE
        carto_editor
)
carto_target(cartographer_editor_camera_tests)
add_test(NAME cartographer_editor_camera_tests
    COMMAND cartographer_editor_camera_tests)

add_executable(cartographer_desktop_translate_gizmo_tests
    desktop_translate_gizmo_tests.cpp)
target_include_directories(cartographer_desktop_translate_gizmo_tests
    PRIVATE "${PROJECT_SOURCE_DIR}/apps/desktop")
target_link_libraries(cartographer_desktop_translate_gizmo_tests PRIVATE carto_ui)
carto_target(cartographer_desktop_translate_gizmo_tests)
add_test(NAME cartographer_desktop_translate_gizmo_tests
    COMMAND cartographer_desktop_translate_gizmo_tests)

add_executable(cartographer_desktop_projection_pick_tests
    desktop_projection_pick_tests.cpp)
target_include_directories(cartographer_desktop_projection_pick_tests
    PRIVATE "${PROJECT_SOURCE_DIR}/apps/desktop")
target_link_libraries(cartographer_desktop_projection_pick_tests PRIVATE carto_ui)
carto_target(cartographer_desktop_projection_pick_tests)
add_test(NAME cartographer_desktop_projection_pick_tests
    COMMAND cartographer_desktop_projection_pick_tests)

add_executable(cartographer_editor_camera_projection_tests
    editor_camera_projection_tests.cpp
)
target_link_libraries(cartographer_editor_camera_projection_tests
    PRIVATE carto_editor
)
carto_target(cartographer_editor_camera_projection_tests)
add_test(NAME cartographer_editor_camera_projection_tests
    COMMAND cartographer_editor_camera_projection_tests)

add_executable(cartographer_snap_service_tests
    snap_service_tests.cpp
)
target_link_libraries(cartographer_snap_service_tests
    PRIVATE
        carto_editor
)
carto_target(cartographer_snap_service_tests)
add_test(NAME cartographer_snap_service_tests
    COMMAND cartographer_snap_service_tests)

target_link_libraries(cartographer_public_api_tests
    PRIVATE
        carto_application
        carto_editor
        carto_mesh_attributes
        carto_production
        carto_project
)

carto_target(cartographer_public_api_tests)
add_test(NAME cartographer_public_api_tests COMMAND cartographer_public_api_tests)

target_link_libraries(cartographer_preview_transaction_tests
    PRIVATE
        carto_application
        carto_editor
        carto_ui
)

carto_target(cartographer_preview_transaction_tests)
add_test(NAME cartographer_preview_transaction_tests COMMAND cartographer_preview_transaction_tests)

target_link_libraries(cartographer_ai_tests
    PRIVATE
        carto_ai
        carto_ui
        carto_application
)

carto_target(cartographer_ai_tests)
add_test(NAME cartographer_ai_tests COMMAND cartographer_ai_tests)

target_link_libraries(cartographer_topology_edit_tests
    PRIVATE
        carto_application
        carto_editor
        carto_geometry
        carto_mesh_attributes
)

carto_target(cartographer_topology_edit_tests)
add_test(NAME cartographer_topology_edit_tests COMMAND cartographer_topology_edit_tests)

add_executable(cartographer_reimport_tests
    reimport_tests.cpp
)
target_link_libraries(cartographer_reimport_tests
    PRIVATE
        carto_production
)
carto_target(cartographer_reimport_tests)
add_test(NAME cartographer_reimport_tests COMMAND cartographer_reimport_tests)

add_executable(cartographer_production_capability_profile_tests
    production_capability_profile_tests.cpp
)
target_link_libraries(cartographer_production_capability_profile_tests
    PRIVATE
        carto_production
)
carto_target(cartographer_production_capability_profile_tests)
add_test(NAME cartographer_production_capability_profile_tests
    COMMAND cartographer_production_capability_profile_tests)

add_executable(cartographer_production_recipe_tests
    production_recipe_tests.cpp
)
target_link_libraries(cartographer_production_recipe_tests
    PRIVATE
        carto_production
)
carto_target(cartographer_production_recipe_tests)
add_test(NAME cartographer_production_recipe_tests
    COMMAND cartographer_production_recipe_tests)

add_executable(cartographer_decal_tests
    decal_tests.cpp
)
target_link_libraries(cartographer_decal_tests PRIVATE carto_production)
carto_target(cartographer_decal_tests)
add_test(NAME cartographer_decal_tests COMMAND cartographer_decal_tests)


add_executable(cartographer_semantic_sidecar_tests
    semantic_sidecar_tests.cpp
)
target_link_libraries(cartographer_semantic_sidecar_tests
    PRIVATE
        carto_semantic
        carto_project
        carto_journal
)
carto_target(cartographer_semantic_sidecar_tests)
add_test(NAME cartographer_semantic_sidecar_tests
    COMMAND cartographer_semantic_sidecar_tests)

add_executable(cartographer_semantic_schema_tests
    semantic_schema_tests.cpp
)
target_link_libraries(cartographer_semantic_schema_tests
    PRIVATE
        carto_semantic
)
carto_target(cartographer_semantic_schema_tests)
add_test(NAME cartographer_semantic_schema_tests
    COMMAND cartographer_semantic_schema_tests)

add_executable(cartographer_semantic_lowering_tests
    semantic_lowering_tests.cpp
)
target_link_libraries(cartographer_semantic_lowering_tests
    PRIVATE
        carto_semantic
)
carto_target(cartographer_semantic_lowering_tests)
add_test(NAME cartographer_semantic_lowering_tests
    COMMAND cartographer_semantic_lowering_tests)

add_executable(cartographer_semantic_migration_tests
    semantic_migration_tests.cpp
)
target_link_libraries(cartographer_semantic_migration_tests
    PRIVATE
        carto_semantic
)
carto_target(cartographer_semantic_migration_tests)
add_test(NAME cartographer_semantic_migration_tests
    COMMAND cartographer_semantic_migration_tests)

add_executable(cartographer_semantic_query_tests
    semantic_query_tests.cpp
)
target_link_libraries(cartographer_semantic_query_tests
    PRIVATE
        carto_semantic
        carto_project
        carto_journal
)
carto_target(cartographer_semantic_query_tests)
add_test(NAME cartographer_semantic_query_tests
    COMMAND cartographer_semantic_query_tests)

add_executable(cartographer_connection_port_tests
    connection_port_tests.cpp
)
target_link_libraries(cartographer_connection_port_tests
    PRIVATE
        carto_connection
)
carto_target(cartographer_connection_port_tests)
add_test(NAME cartographer_connection_port_tests
    COMMAND cartographer_connection_port_tests)

add_executable(cartographer_connection_port_graph_tests
    connection_port_graph_tests.cpp
)
target_link_libraries(cartographer_connection_port_graph_tests
    PRIVATE
        carto_connection
)
carto_target(cartographer_connection_port_graph_tests)
add_test(NAME cartographer_connection_port_graph_tests
    COMMAND cartographer_connection_port_graph_tests)

add_executable(cartographer_physical_mass_tests
    physical_mass_tests.cpp
)
target_link_libraries(cartographer_physical_mass_tests
    PRIVATE
        carto_physical
)
carto_target(cartographer_physical_mass_tests)
add_test(NAME cartographer_physical_mass_tests
    COMMAND cartographer_physical_mass_tests)

add_executable(cartographer_physical_twin_tests
    physical_twin_tests.cpp
)
target_link_libraries(cartographer_physical_twin_tests
    PRIVATE
        carto_physical
)
carto_target(cartographer_physical_twin_tests)
add_test(NAME cartographer_physical_twin_tests
    COMMAND cartographer_physical_twin_tests)

add_executable(cartographer_surface_ledger_tests
    surface_ledger_tests.cpp
)
target_link_libraries(cartographer_surface_ledger_tests
    PRIVATE
        carto_physical
)
carto_target(cartographer_surface_ledger_tests)
add_test(NAME cartographer_surface_ledger_tests
    COMMAND cartographer_surface_ledger_tests)

add_executable(cartographer_collision_candidate_tests
    collision_candidate_tests.cpp
)
target_link_libraries(cartographer_collision_candidate_tests
    PRIVATE
        carto_collision
)
carto_target(cartographer_collision_candidate_tests)
add_test(NAME cartographer_collision_candidate_tests
    COMMAND cartographer_collision_candidate_tests)

add_executable(cartographer_collision_policy_tests
    collision_policy_tests.cpp
)
target_link_libraries(cartographer_collision_policy_tests
    PRIVATE
        carto_collision
)
carto_target(cartographer_collision_policy_tests)
add_test(NAME cartographer_collision_policy_tests
    COMMAND cartographer_collision_policy_tests)

add_executable(cartographer_navgraph_tests
    navgraph_tests.cpp
)
target_link_libraries(cartographer_navgraph_tests
    PRIVATE
        carto_navgraph
        carto_assets
        carto_production
)
carto_target(cartographer_navgraph_tests)
add_test(NAME cartographer_navgraph_tests COMMAND cartographer_navgraph_tests)

add_executable(cartographer_navgraph_agent_profile_tests
    navgraph_agent_profile_tests.cpp
)
target_link_libraries(cartographer_navgraph_agent_profile_tests
    PRIVATE
        carto_navgraph
        carto_assets
)
carto_target(cartographer_navgraph_agent_profile_tests)
add_test(NAME cartographer_navgraph_agent_profile_tests
    COMMAND cartographer_navgraph_agent_profile_tests)

add_executable(cartographer_kinematic_graph_tests
    kinematic_graph_tests.cpp
)
target_link_libraries(cartographer_kinematic_graph_tests
    PRIVATE
        carto_kinematic
)
carto_target(cartographer_kinematic_graph_tests)
add_test(NAME cartographer_kinematic_graph_tests
    COMMAND cartographer_kinematic_graph_tests)

add_executable(cartographer_kinematic_identity_tests
    kinematic_identity_tests.cpp
)
target_link_libraries(cartographer_kinematic_identity_tests
    PRIVATE
        carto_kinematic
)
carto_target(cartographer_kinematic_identity_tests)
add_test(NAME cartographer_kinematic_identity_tests
    COMMAND cartographer_kinematic_identity_tests)

add_executable(cartographer_kinematic_limits_tests
    kinematic_limits_tests.cpp
)
target_link_libraries(cartographer_kinematic_limits_tests
    PRIVATE
        carto_kinematic
)
carto_target(cartographer_kinematic_limits_tests)
add_test(NAME cartographer_kinematic_limits_tests
    COMMAND cartographer_kinematic_limits_tests)

add_executable(cartographer_temporal_channel_tests
    temporal_channel_tests.cpp
)
target_link_libraries(cartographer_temporal_channel_tests
    PRIVATE
        carto_temporal
)
carto_target(cartographer_temporal_channel_tests)
add_test(NAME cartographer_temporal_channel_tests
    COMMAND cartographer_temporal_channel_tests)

add_executable(cartographer_motion_sequence_tests
    motion_sequence_tests.cpp
)
target_link_libraries(cartographer_motion_sequence_tests
    PRIVATE
        carto_temporal
)
carto_target(cartographer_motion_sequence_tests)
add_test(NAME cartographer_motion_sequence_tests
    COMMAND cartographer_motion_sequence_tests)

add_executable(cartographer_temporal_sampling_tests
    temporal_sampling_tests.cpp
)
target_link_libraries(cartographer_temporal_sampling_tests
    PRIVATE
        carto_temporal
)
carto_target(cartographer_temporal_sampling_tests)
add_test(NAME cartographer_temporal_sampling_tests
    COMMAND cartographer_temporal_sampling_tests)

add_executable(cartographer_temporal_geometry_sequence_tests
    temporal_geometry_sequence_tests.cpp
)
target_link_libraries(cartographer_temporal_geometry_sequence_tests
    PRIVATE
        carto_temporal
)
carto_target(cartographer_temporal_geometry_sequence_tests)
add_test(NAME cartographer_temporal_geometry_sequence_tests
    COMMAND cartographer_temporal_geometry_sequence_tests)

add_executable(cartographer_archetype_inference_tests
    archetype_inference_tests.cpp
)
target_link_libraries(cartographer_archetype_inference_tests
    PRIVATE
        carto_archetype
)
carto_target(cartographer_archetype_inference_tests)
add_test(NAME cartographer_archetype_inference_tests
    COMMAND cartographer_archetype_inference_tests)

add_executable(cartographer_instance_identity_tests
    instance_identity_tests.cpp
)
target_link_libraries(cartographer_instance_identity_tests
    PRIVATE
        carto_archetype
)
carto_target(cartographer_instance_identity_tests)
add_test(NAME cartographer_instance_identity_tests
    COMMAND cartographer_instance_identity_tests)

add_executable(cartographer_verification_capability_ledger_tests
    verification_capability_ledger_tests.cpp
)
target_link_libraries(cartographer_verification_capability_ledger_tests
    PRIVATE
        carto_verification
        carto_journal
)
carto_target(cartographer_verification_capability_ledger_tests)
add_test(NAME cartographer_verification_capability_ledger_tests
    COMMAND cartographer_verification_capability_ledger_tests)

add_executable(cartographer_verification_donor_promotion_tests
    verification_donor_promotion_tests.cpp
)
target_link_libraries(cartographer_verification_donor_promotion_tests
    PRIVATE
        carto_verification
)
carto_target(cartographer_verification_donor_promotion_tests)
add_test(NAME cartographer_verification_donor_promotion_tests
    COMMAND cartographer_verification_donor_promotion_tests)

add_executable(cartographer_verification_failure_injection_tests
    verification_failure_injection_tests.cpp
)
target_link_libraries(cartographer_verification_failure_injection_tests
    PRIVATE
        carto_verification
        carto_journal
)
carto_target(cartographer_verification_failure_injection_tests)
add_test(NAME cartographer_verification_failure_injection_tests
    COMMAND cartographer_verification_failure_injection_tests)

add_executable(cartographer_verification_regression_gates_tests
    verification_regression_gates_tests.cpp
)
target_link_libraries(cartographer_verification_regression_gates_tests
    PRIVATE
        carto_verification
        carto_journal
)
carto_target(cartographer_verification_regression_gates_tests)
add_test(NAME cartographer_verification_regression_gates_tests
    COMMAND cartographer_verification_regression_gates_tests)

add_executable(cartographer_verification_evidence_report_tests
    verification_evidence_report_tests.cpp
)
target_link_libraries(cartographer_verification_evidence_report_tests
    PRIVATE
        carto_verification
        carto_journal
)
carto_target(cartographer_verification_evidence_report_tests)
add_test(NAME cartographer_verification_evidence_report_tests
    COMMAND cartographer_verification_evidence_report_tests)

add_executable(cartographer_verification_corrupt_artifact_tests
    verification_corrupt_artifact_tests.cpp
)
target_link_libraries(cartographer_verification_corrupt_artifact_tests
    PRIVATE
        carto_verification
        carto_journal
)
carto_target(cartographer_verification_corrupt_artifact_tests)
add_test(NAME cartographer_verification_corrupt_artifact_tests
    COMMAND cartographer_verification_corrupt_artifact_tests)

add_executable(cartographer_community_market_tests
    community_market_tests.cpp
)
target_link_libraries(cartographer_community_market_tests
    PRIVATE
        carto_market
)
carto_target(cartographer_community_market_tests)
add_test(NAME cartographer_community_market_tests
    COMMAND cartographer_community_market_tests)

add_executable(cartographer_source_asset_registry_tests
    source_asset_registry_tests.cpp
)
target_link_libraries(cartographer_source_asset_registry_tests PRIVATE carto_assets)
carto_target(cartographer_source_asset_registry_tests)
add_test(NAME cartographer_source_asset_registry_tests
    COMMAND cartographer_source_asset_registry_tests)

add_executable(cartographer_project_source_asset_registry_tests
    project_source_asset_registry_tests.cpp
)
target_link_libraries(cartographer_project_source_asset_registry_tests
    PRIVATE carto_project carto_journal)
carto_target(cartographer_project_source_asset_registry_tests)
add_test(NAME cartographer_project_source_asset_registry_tests
    COMMAND cartographer_project_source_asset_registry_tests)

add_executable(cartographer_project_authoring_standards_tests
    project_authoring_standards_tests.cpp
)
target_link_libraries(cartographer_project_authoring_standards_tests
    PRIVATE
        carto_application
        carto_ui
)
carto_target(cartographer_project_authoring_standards_tests)
add_test(NAME cartographer_project_authoring_standards_tests
    COMMAND cartographer_project_authoring_standards_tests)

add_executable(cartographer_sqlite_authoring_database_tests
    sqlite_authoring_database_tests.cpp
)
target_link_libraries(cartographer_sqlite_authoring_database_tests
    PRIVATE carto_project)
target_include_directories(cartographer_sqlite_authoring_database_tests
    PRIVATE "${CMAKE_SOURCE_DIR}/libs/project/src")
target_compile_definitions(cartographer_sqlite_authoring_database_tests
    PRIVATE CARTO_SQLITE_TEST_FAULT_INJECTION=1)
carto_target(cartographer_sqlite_authoring_database_tests)
add_test(NAME cartographer_sqlite_authoring_database_tests
    COMMAND cartographer_sqlite_authoring_database_tests
        "$<TARGET_FILE:cartographer_sqlite_authoring_database_tests>")

# Character-production capability family (docuseries Chapters 04-17).
add_executable(cartographer_character_anatomy_tests
    character_anatomy_tests.cpp
)
target_link_libraries(cartographer_character_anatomy_tests PRIVATE carto_character)
carto_target(cartographer_character_anatomy_tests)
add_test(NAME cartographer_character_anatomy_tests COMMAND cartographer_character_anatomy_tests)

add_executable(cartographer_character_foundation_tests
    character_foundation_tests.cpp
)
target_link_libraries(cartographer_character_foundation_tests PRIVATE carto_character)
carto_target(cartographer_character_foundation_tests)
add_test(NAME cartographer_character_foundation_tests COMMAND cartographer_character_foundation_tests)

add_executable(cartographer_autorig_analysis_tests
    autorig_analysis_tests.cpp
)
target_link_libraries(cartographer_autorig_analysis_tests PRIVATE carto_character)
carto_target(cartographer_autorig_analysis_tests)
add_test(NAME cartographer_autorig_analysis_tests COMMAND cartographer_autorig_analysis_tests)

add_executable(cartographer_autorig_candidate_tests
    autorig_candidate_tests.cpp
)
target_link_libraries(cartographer_autorig_candidate_tests PRIVATE carto_character)
carto_target(cartographer_autorig_candidate_tests)
add_test(NAME cartographer_autorig_candidate_tests COMMAND cartographer_autorig_candidate_tests)

add_executable(cartographer_autorig_graph_handoff_tests autorig_graph_handoff_tests.cpp)
target_link_libraries(cartographer_autorig_graph_handoff_tests PRIVATE carto_character)
carto_target(cartographer_autorig_graph_handoff_tests)
add_test(NAME cartographer_autorig_graph_handoff_tests COMMAND cartographer_autorig_graph_handoff_tests)


add_executable(cartographer_selection_frame_tests selection_frame_sprint_tests.cpp)
target_link_libraries(cartographer_selection_frame_tests PRIVATE carto_editor carto_geometry)
carto_target(cartographer_selection_frame_tests)
add_test(NAME cartographer_selection_frame_tests COMMAND cartographer_selection_frame_tests)

add_executable(cartographer_transferred_weight_record_tests transferred_weight_record_tests.cpp)
target_link_libraries(cartographer_transferred_weight_record_tests PRIVATE carto_weights)
carto_target(cartographer_transferred_weight_record_tests)
add_test(NAME cartographer_transferred_weight_record_tests COMMAND cartographer_transferred_weight_record_tests)

add_executable(cartographer_rig_record_tests rig_record_tests.cpp)
target_link_libraries(cartographer_rig_record_tests PRIVATE carto_character)
carto_target(cartographer_rig_record_tests)
add_test(NAME cartographer_rig_record_tests COMMAND cartographer_rig_record_tests)

add_executable(cartographer_accepted_autorig_project_tests accepted_autorig_project_tests.cpp)
target_link_libraries(cartographer_accepted_autorig_project_tests PRIVATE carto_project carto_character carto_weights carto_journal carto_io)
carto_target(cartographer_accepted_autorig_project_tests)
add_test(NAME cartographer_accepted_autorig_project_tests COMMAND cartographer_accepted_autorig_project_tests)

add_executable(cartographer_autorig_pose_skin_tests autorig_pose_skin_tests.cpp)
target_link_libraries(cartographer_autorig_pose_skin_tests PRIVATE carto_character carto_pose carto_deform)
carto_target(cartographer_autorig_pose_skin_tests)
add_test(NAME cartographer_autorig_pose_skin_tests COMMAND cartographer_autorig_pose_skin_tests)

add_executable(cartographer_ik_fk_authoring_tests ik_fk_authoring_tests.cpp)
target_link_libraries(cartographer_ik_fk_authoring_tests PRIVATE carto_pose)
carto_target(cartographer_ik_fk_authoring_tests)
add_test(NAME cartographer_ik_fk_authoring_tests COMMAND cartographer_ik_fk_authoring_tests)

add_executable(cartographer_ik_fk_mode_key_intent_tests ik_fk_mode_key_intent_tests.cpp)
target_link_libraries(cartographer_ik_fk_mode_key_intent_tests PRIVATE carto_pose carto_motion)
carto_target(cartographer_ik_fk_mode_key_intent_tests)
add_test(NAME cartographer_ik_fk_mode_key_intent_tests COMMAND cartographer_ik_fk_mode_key_intent_tests)

add_executable(cartographer_ik_control_frame_tests ik_control_frame_tests.cpp)
target_link_libraries(cartographer_ik_control_frame_tests PRIVATE carto_pose)
carto_target(cartographer_ik_control_frame_tests)
add_test(NAME cartographer_ik_control_frame_tests COMMAND cartographer_ik_control_frame_tests)

add_executable(cartographer_autorig_ik_fk_project_tests autorig_ik_fk_project_tests.cpp)
target_link_libraries(cartographer_autorig_ik_fk_project_tests PRIVATE carto_project carto_journal)
carto_target(cartographer_autorig_ik_fk_project_tests)
add_test(NAME cartographer_autorig_ik_fk_project_tests COMMAND cartographer_autorig_ik_fk_project_tests)

add_executable(cartographer_application_autorig_history_tests application_autorig_history_tests.cpp)
target_link_libraries(cartographer_application_autorig_history_tests PRIVATE carto_application)
carto_target(cartographer_application_autorig_history_tests)
add_test(NAME cartographer_application_autorig_history_tests COMMAND cartographer_application_autorig_history_tests)

add_executable(cartographer_application_mode_key_draft_tests application_mode_key_draft_tests.cpp)
target_link_libraries(cartographer_application_mode_key_draft_tests PRIVATE carto_application)
carto_target(cartographer_application_mode_key_draft_tests)
add_test(NAME cartographer_application_mode_key_draft_tests COMMAND cartographer_application_mode_key_draft_tests)

add_executable(cartographer_application_ik_fk_key_acceptance_tests application_ik_fk_key_acceptance_tests.cpp)
target_link_libraries(cartographer_application_ik_fk_key_acceptance_tests PRIVATE carto_ui)
carto_target(cartographer_application_ik_fk_key_acceptance_tests)
add_test(NAME cartographer_application_ik_fk_key_acceptance_tests COMMAND cartographer_application_ik_fk_key_acceptance_tests)

add_executable(cartographer_control_workspace_project_format_tests control_workspace_project_format_tests.cpp)
target_link_libraries(cartographer_control_workspace_project_format_tests PRIVATE carto_project)
carto_target(cartographer_control_workspace_project_format_tests)
add_test(NAME cartographer_control_workspace_project_format_tests COMMAND cartographer_control_workspace_project_format_tests)

add_executable(cartographer_unadmitted_mode_key_project_format_tests unadmitted_mode_key_project_format_tests.cpp)
target_link_libraries(cartographer_unadmitted_mode_key_project_format_tests PRIVATE carto_project)
carto_target(cartographer_unadmitted_mode_key_project_format_tests)
add_test(NAME cartographer_unadmitted_mode_key_project_format_tests COMMAND cartographer_unadmitted_mode_key_project_format_tests)

add_executable(cartographer_autorig_constraints_tests
    autorig_constraints_tests.cpp
)
target_link_libraries(cartographer_autorig_constraints_tests PRIVATE carto_character)
carto_target(cartographer_autorig_constraints_tests)
add_test(NAME cartographer_autorig_constraints_tests
    COMMAND cartographer_autorig_constraints_tests)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/character_module_tests.cpp")
    add_executable(cartographer_character_module_tests
        character_module_tests.cpp
    )
    target_link_libraries(cartographer_character_module_tests PRIVATE carto_character)
    carto_target(cartographer_character_module_tests)
    add_test(NAME cartographer_character_module_tests COMMAND cartographer_character_module_tests)
endif()

add_executable(cartographer_rig_module_project_tests
    rig_module_project_tests.cpp
)
target_link_libraries(cartographer_rig_module_project_tests
    PRIVATE
        carto_character
        carto_journal
        carto_project
)
carto_target(cartographer_rig_module_project_tests)
add_test(NAME cartographer_rig_module_project_tests
    COMMAND cartographer_rig_module_project_tests)

add_executable(cartographer_character_records_project_tests
    character_records_project_tests.cpp
)
target_link_libraries(cartographer_character_records_project_tests
    PRIVATE
        carto_journal
        carto_motion
        carto_pose
        carto_project
        carto_weights
)
carto_target(cartographer_character_records_project_tests)
add_test(NAME cartographer_character_records_project_tests
    COMMAND cartographer_character_records_project_tests)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/workspace_tests.cpp")
    add_executable(cartographer_workspace_tests
        workspace_tests.cpp
    )
    target_link_libraries(cartographer_workspace_tests
        PRIVATE
            carto_workspace
            carto_journal
    )
    carto_target(cartographer_workspace_tests)
    add_test(NAME cartographer_workspace_tests COMMAND cartographer_workspace_tests)
endif()

add_executable(cartographer_workspace_control_axis_track_tests workspace_control_axis_track_tests.cpp)
target_link_libraries(cartographer_workspace_control_axis_track_tests PRIVATE carto_workspace)
carto_target(cartographer_workspace_control_axis_track_tests)
add_test(NAME cartographer_workspace_control_axis_track_tests COMMAND cartographer_workspace_control_axis_track_tests)
# This full default64MiB aggregate/roundtrip pressure case is intentionally
# retained in unoptimized serial builds; do not shrink its data or assertions.
set_tests_properties(cartographer_workspace_control_axis_track_tests PROPERTIES TIMEOUT 600)

add_executable(cartographer_workspace_control_track_batch_tests workspace_control_track_batch_tests.cpp)
target_link_libraries(cartographer_workspace_control_track_batch_tests PRIVATE carto_workspace)
carto_target(cartographer_workspace_control_track_batch_tests)
add_test(NAME cartographer_workspace_control_track_batch_tests COMMAND cartographer_workspace_control_track_batch_tests)

add_executable(cartographer_character_production_tests
    character_production_tests.cpp
)
target_link_libraries(cartographer_character_production_tests PRIVATE carto_production carto_kinematic)
carto_target(cartographer_character_production_tests)
add_test(NAME cartographer_character_production_tests COMMAND cartographer_character_production_tests)

add_executable(cartographer_weights_tests
    weights_tests.cpp
)
target_link_libraries(cartographer_weights_tests PRIVATE carto_weights)
carto_target(cartographer_weights_tests)
add_test(NAME cartographer_weights_tests COMMAND cartographer_weights_tests)

add_executable(cartographer_pose_tests
    pose_tests.cpp
)
target_link_libraries(cartographer_pose_tests PRIVATE carto_pose)
carto_target(cartographer_pose_tests)
add_test(NAME cartographer_pose_tests COMMAND cartographer_pose_tests)

add_executable(cartographer_terrain_contact_tests
    terrain_contact_tests.cpp
)
target_link_libraries(cartographer_terrain_contact_tests PRIVATE carto_pose)
carto_target(cartographer_terrain_contact_tests)
add_test(NAME cartographer_terrain_contact_tests COMMAND cartographer_terrain_contact_tests)

add_executable(cartographer_constraint_arbitration_safety_tests constraint_arbitration_safety_tests.cpp)
target_link_libraries(cartographer_constraint_arbitration_safety_tests PRIVATE carto_pose)
carto_target(cartographer_constraint_arbitration_safety_tests)
add_test(NAME cartographer_constraint_arbitration_safety_tests COMMAND cartographer_constraint_arbitration_safety_tests)

add_executable(cartographer_deform_tests
    deform_tests.cpp
)
target_link_libraries(cartographer_deform_tests PRIVATE carto_deform)
carto_target(cartographer_deform_tests)
add_test(NAME cartographer_deform_tests COMMAND cartographer_deform_tests)

add_executable(cartographer_anatomical_contract_tests
    anatomical_contract_tests.cpp
)
target_link_libraries(cartographer_anatomical_contract_tests PRIVATE carto_deform)
carto_target(cartographer_anatomical_contract_tests)
add_test(NAME cartographer_anatomical_contract_tests COMMAND cartographer_anatomical_contract_tests)

add_executable(cartographer_face_tests
    face_tests.cpp
)
target_link_libraries(cartographer_face_tests PRIVATE carto_face)
carto_target(cartographer_face_tests)
add_test(NAME cartographer_face_tests COMMAND cartographer_face_tests)

add_executable(cartographer_motion_tests
    motion_tests.cpp
)
target_link_libraries(cartographer_motion_tests PRIVATE carto_motion)
carto_target(cartographer_motion_tests)
add_test(NAME cartographer_motion_tests COMMAND cartographer_motion_tests)

add_executable(cartographer_motion_step_curve_tests motion_step_curve_tests.cpp)
target_link_libraries(cartographer_motion_step_curve_tests PRIVATE carto_motion)
carto_target(cartographer_motion_step_curve_tests)
add_test(NAME cartographer_motion_step_curve_tests COMMAND cartographer_motion_step_curve_tests)

add_executable(cartographer_sim_tests
    sim_tests.cpp
)
target_link_libraries(cartographer_sim_tests PRIVATE carto_sim)
carto_target(cartographer_sim_tests)
add_test(NAME cartographer_sim_tests COMMAND cartographer_sim_tests)

add_executable(cartographer_gpudef_tests
    gpudef_tests.cpp
)
target_link_libraries(cartographer_gpudef_tests PRIVATE carto_gpudef)
carto_target(cartographer_gpudef_tests)
add_test(NAME cartographer_gpudef_tests COMMAND cartographer_gpudef_tests)

add_executable(cartographer_d3d12_ui_retirement_tests d3d12_ui_retirement_tests.cpp)
carto_target(cartographer_d3d12_ui_retirement_tests)
add_test(NAME cartographer_d3d12_ui_retirement_tests COMMAND cartographer_d3d12_ui_retirement_tests)
add_executable(cartographer_d3d12_platform_frame_admission_tests d3d12_platform_frame_admission_tests.cpp)
carto_target(cartographer_d3d12_platform_frame_admission_tests)
add_test(NAME cartographer_d3d12_platform_frame_admission_tests COMMAND cartographer_d3d12_platform_frame_admission_tests)
add_executable(cartographer_d3d12_bounded_fence_wait_tests d3d12_bounded_fence_wait_tests.cpp)
carto_target(cartographer_d3d12_bounded_fence_wait_tests)
add_test(NAME cartographer_d3d12_bounded_fence_wait_tests COMMAND cartographer_d3d12_bounded_fence_wait_tests)
add_executable(cartographer_detached_window_retirement_tests detached_window_retirement_tests.cpp)
carto_target(cartographer_detached_window_retirement_tests)
add_test(NAME cartographer_detached_window_retirement_tests COMMAND cartographer_detached_window_retirement_tests)

add_executable(cartographer_uv_planar_projection_tests uv_planar_projection_tests.cpp)
target_link_libraries(cartographer_uv_planar_projection_tests PRIVATE carto_production)
carto_target(cartographer_uv_planar_projection_tests)
add_test(NAME cartographer_uv_planar_projection_tests COMMAND cartographer_uv_planar_projection_tests)

add_executable(cartographer_uv_relax_tests uv_relax_tests.cpp)
target_link_libraries(cartographer_uv_relax_tests PRIVATE carto_production)
carto_target(cartographer_uv_relax_tests)
add_test(NAME cartographer_uv_relax_tests COMMAND cartographer_uv_relax_tests)

add_executable(cartographer_cad_extraction_adapter_tests cad_extraction_adapter_tests.cpp)
target_link_libraries(cartographer_cad_extraction_adapter_tests PRIVATE carto_engineering)
carto_target(cartographer_cad_extraction_adapter_tests)
add_test(NAME cartographer_cad_extraction_adapter_tests COMMAND cartographer_cad_extraction_adapter_tests)

add_executable(cartographer_native_project_source_tests native_project_source_tests.cpp)
target_link_libraries(cartographer_native_project_source_tests PRIVATE carto_native_source)
carto_target(cartographer_native_project_source_tests)
add_test(NAME cartographer_native_project_source_tests COMMAND cartographer_native_project_source_tests)

# Default test-owned temporary files to the writable build tree. An explicit
# short root supports Windows fixtures with deeply nested publication paths.
# Separate directories prevent suites from colliding on fixed temporary names.
set(CARTO_TEST_TEMP_ROOT "${CMAKE_CURRENT_BINARY_DIR}/.ctest-tmp" CACHE PATH
    "Absolute test scratch root; use a short writable path for nested Windows fixtures")
if(NOT IS_ABSOLUTE "${CARTO_TEST_TEMP_ROOT}")
    message(FATAL_ERROR "CARTO_TEST_TEMP_ROOT must be an absolute writable scratch path")
endif()
add_executable(cartographer_native_presentation_tests native_presentation_tests.cpp)
carto_target(cartographer_native_presentation_tests)
add_test(NAME cartographer_native_presentation_tests COMMAND cartographer_native_presentation_tests)
set_tests_properties(cartographer_native_presentation_tests PROPERTIES TIMEOUT 30)

# Exercise the bundled Vulkan callbacks with injected function pointers only.
# These CPU tests create no Vulkan instance/device and link no Vulkan loader.
# The Vulkan backend supplies the required SDK headers. A D3D12-only desktop
# must remain buildable without an unrelated Vulkan SDK.
if(TARGET carto_imgui AND CARTO_ENABLE_VULKAN)
    add_executable(cartographer_imgui_platform_presentation_tests
        imgui_platform_presentation_tests.cpp
        ${CARTO_IMGUI_ROOT}/imgui.cpp
        ${CARTO_IMGUI_ROOT}/imgui_draw.cpp
        ${CARTO_IMGUI_ROOT}/imgui_tables.cpp
        ${CARTO_IMGUI_ROOT}/imgui_widgets.cpp)
    target_compile_features(cartographer_imgui_platform_presentation_tests PRIVATE cxx_std_20)
    target_include_directories(cartographer_imgui_platform_presentation_tests PRIVATE
        ${CARTO_IMGUI_ROOT} ${Vulkan_INCLUDE_DIRS})
    target_link_libraries(cartographer_imgui_platform_presentation_tests PRIVATE user32 gdi32)
    add_test(NAME cartographer_imgui_platform_presentation_tests
        COMMAND cartographer_imgui_platform_presentation_tests)
    set_tests_properties(cartographer_imgui_platform_presentation_tests PROPERTIES TIMEOUT 20)
endif()

add_executable(cartographer_visual_baseline_tests visual_baseline_tests.cpp)
target_link_libraries(cartographer_visual_baseline_tests PRIVATE carto_render)
target_compile_definitions(cartographer_visual_baseline_tests
    PRIVATE CARTO_VISUAL_BASELINE_DIR="${CMAKE_CURRENT_LIST_DIR}/visual_baselines")
carto_target(cartographer_visual_baseline_tests)
add_test(NAME cartographer_visual_baseline_tests COMMAND cartographer_visual_baseline_tests)
set_tests_properties(cartographer_visual_baseline_tests PROPERTIES TIMEOUT 30)

add_executable(cartographer_native_lifetime_followon_tests native_lifetime_followon_tests.cpp)
carto_target(cartographer_native_lifetime_followon_tests)
add_test(NAME cartographer_native_lifetime_followon_tests COMMAND cartographer_native_lifetime_followon_tests)
set_tests_properties(cartographer_native_lifetime_followon_tests PROPERTIES TIMEOUT 30)

add_test(NAME cartographer_desktop_admission_boundary
    COMMAND ${CMAKE_COMMAND} "-DCARTO_SOURCE_ROOT=${PROJECT_SOURCE_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/desktop_admission_boundary.cmake")
set_tests_properties(cartographer_desktop_admission_boundary PROPERTIES TIMEOUT 30)

add_executable(cartographer_gltf_material_export_tests gltf_material_export_tests.cpp)
add_executable(cartographer_gltf_scene_import_tests gltf_scene_import_tests.cpp)
add_executable(cartographer_object_aging_tests object_aging_tests.cpp)
target_link_libraries(cartographer_object_aging_tests PRIVATE carto_application carto_io carto_ui)
carto_target(cartographer_object_aging_tests)
add_test(NAME cartographer_object_aging_tests COMMAND cartographer_object_aging_tests)
set_tests_properties(cartographer_object_aging_tests PROPERTIES TIMEOUT 120)
add_executable(cartographer_jpeg_decode_tests jpeg_decode_tests.cpp)
target_link_libraries(cartographer_jpeg_decode_tests PRIVATE carto_io)
carto_target(cartographer_jpeg_decode_tests)
add_test(NAME cartographer_jpeg_decode_tests COMMAND cartographer_jpeg_decode_tests)
target_link_libraries(cartographer_gltf_scene_import_tests PRIVATE carto_application carto_io carto_ui)
carto_target(cartographer_gltf_scene_import_tests)
add_test(NAME cartographer_gltf_scene_import_tests COMMAND cartographer_gltf_scene_import_tests)
target_link_libraries(cartographer_gltf_material_export_tests PRIVATE carto_io carto_editor carto_application carto_ui)
carto_target(cartographer_gltf_material_export_tests)
add_test(NAME cartographer_gltf_material_export_tests COMMAND cartographer_gltf_material_export_tests)

if(TARGET cartographer_cli)
    add_dependencies(cartographer_gltf_scene_import_tests cartographer_cli)
    add_test(NAME cartographer_gltf_scene_cli_import_tests
        COMMAND ${CMAKE_COMMAND}
            "-DCARTO_CLI=$<TARGET_FILE:cartographer_cli>"
            "-DCARTO_FIXTURE=$<TARGET_FILE:cartographer_gltf_scene_import_tests>"
            "-DCARTO_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/run_gltf_scene_cli_tests.cmake")
    set_tests_properties(cartographer_gltf_scene_cli_import_tests PROPERTIES RUN_SERIAL TRUE)
    add_dependencies(cartographer_gltf_material_export_tests cartographer_cli)
    add_test(NAME cartographer_gltf_material_cli_export_tests
        COMMAND ${CMAKE_COMMAND}
            "-DCARTO_CLI=$<TARGET_FILE:cartographer_cli>"
            "-DCARTO_FIXTURE=$<TARGET_FILE:cartographer_gltf_material_export_tests>"
            "-DCARTO_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/run_gltf_material_cli_tests.cmake")
    set_tests_properties(cartographer_gltf_material_cli_export_tests PROPERTIES RUN_SERIAL TRUE)
endif()

add_executable(cartographer_material_assignment_integration_tests material_assignment_integration_tests.cpp)
target_link_libraries(cartographer_material_assignment_integration_tests PRIVATE carto_application carto_io)
carto_target(cartographer_material_assignment_integration_tests)
add_test(NAME cartographer_material_assignment_integration_tests COMMAND cartographer_material_assignment_integration_tests)

add_executable(cartographer_hdr_environment_integration_tests hdr_environment_integration_tests.cpp)
add_executable(cartographer_body_skeleton_application_tests body_skeleton_application_tests.cpp)
target_link_libraries(cartographer_body_skeleton_application_tests PRIVATE carto_application carto_io)
carto_target(cartographer_body_skeleton_application_tests)
add_test(NAME cartographer_body_skeleton_application_tests COMMAND cartographer_body_skeleton_application_tests)
add_executable(cartographer_shared_rig_application_tests shared_rig_application_tests.cpp)
target_link_libraries(cartographer_shared_rig_application_tests PRIVATE carto_application carto_io)
carto_target(cartographer_shared_rig_application_tests)
add_test(NAME cartographer_shared_rig_application_tests COMMAND cartographer_shared_rig_application_tests)
target_link_libraries(cartographer_hdr_environment_integration_tests PRIVATE carto_application carto_io)
carto_target(cartographer_hdr_environment_integration_tests)
add_test(NAME cartographer_hdr_environment_integration_tests COMMAND cartographer_hdr_environment_integration_tests)

get_property(CARTO_REGISTERED_TESTS DIRECTORY PROPERTY TESTS)
set(CARTO_TEST_TEMP_INDEX 0)
foreach(CARTO_TEST_NAME IN LISTS CARTO_REGISTERED_TESTS)
    math(EXPR CARTO_TEST_TEMP_INDEX "${CARTO_TEST_TEMP_INDEX} + 1")
    set(CARTO_TEST_TEMP_DIR "${CARTO_TEST_TEMP_ROOT}/${CARTO_TEST_TEMP_INDEX}")
    file(MAKE_DIRECTORY "${CARTO_TEST_TEMP_DIR}")
    set_tests_properties("${CARTO_TEST_NAME}" PROPERTIES
        ENVIRONMENT
            "TMP=${CARTO_TEST_TEMP_DIR};TEMP=${CARTO_TEST_TEMP_DIR};TMPDIR=${CARTO_TEST_TEMP_DIR}")
endforeach()

if(CARTO_ENABLE_D3D12)
    add_executable(cartographer_authoring_gpu_viewport_tests authoring_gpu_viewport_tests.cpp)
    target_link_libraries(cartographer_authoring_gpu_viewport_tests PRIVATE carto_d3d12_viewport)
    carto_target(cartographer_authoring_gpu_viewport_tests)
    add_test(NAME cartographer_authoring_gpu_viewport_tests COMMAND cartographer_authoring_gpu_viewport_tests)
    add_executable(cartographer_authoring_gpu_geometry_budget_tests authoring_gpu_geometry_budget_tests.cpp)
    target_link_libraries(cartographer_authoring_gpu_geometry_budget_tests PRIVATE carto_d3d12_viewport)
    carto_target(cartographer_authoring_gpu_geometry_budget_tests)
    add_test(NAME cartographer_authoring_gpu_geometry_budget_tests COMMAND cartographer_authoring_gpu_geometry_budget_tests)
    set_tests_properties(cartographer_authoring_gpu_geometry_budget_tests PROPERTIES TIMEOUT 300 LABELS "GPU")
    add_test(NAME cartographer_authoring_gpu_graphics_table_tests COMMAND cartographer_authoring_gpu_viewport_tests --graphics-table-only)
    add_test(NAME cartographer_authoring_gpu_optical_tests COMMAND cartographer_authoring_gpu_viewport_tests --optical-only)
    add_test(NAME cartographer_authoring_gpu_screen_refraction_tests COMMAND cartographer_authoring_gpu_viewport_tests --scene-refraction-only)
    set_tests_properties(cartographer_authoring_gpu_screen_refraction_tests PROPERTIES RUN_SERIAL TRUE)
    add_test(NAME cartographer_authoring_gpu_contact_shadow_tests COMMAND cartographer_authoring_gpu_viewport_tests --contact-shadows-only)
    set_tests_properties(cartographer_authoring_gpu_contact_shadow_tests PROPERTIES RUN_SERIAL TRUE)
    set_tests_properties(cartographer_authoring_gpu_optical_tests PROPERTIES RUN_SERIAL TRUE)
    add_executable(cartographer_authoring_packet_gpu_tests authoring_packet_gpu_tests.cpp)
    target_link_libraries(cartographer_authoring_packet_gpu_tests PRIVATE carto_d3d12)
    target_include_directories(cartographer_authoring_packet_gpu_tests PRIVATE "${PROJECT_BINARY_DIR}/libs/d3d12/generated")
    carto_target(cartographer_authoring_packet_gpu_tests)
    add_test(NAME cartographer_authoring_packet_gpu_tests COMMAND cartographer_authoring_packet_gpu_tests)
    set_tests_properties(cartographer_authoring_packet_gpu_tests PROPERTIES RUN_SERIAL TRUE)
    add_executable(cartographer_authoring_shader_compile_tests authoring_shader_compile_tests.cpp)
    target_link_libraries(cartographer_authoring_shader_compile_tests PRIVATE carto_d3d12)
    target_include_directories(cartographer_authoring_shader_compile_tests PRIVATE "${PROJECT_BINARY_DIR}/libs/d3d12/generated")
    carto_target(cartographer_authoring_shader_compile_tests)
    add_test(NAME cartographer_authoring_shader_compile_tests COMMAND cartographer_authoring_shader_compile_tests)
    set_tests_properties(cartographer_authoring_shader_compile_tests PROPERTIES TIMEOUT 120)
    # Exercise an explicitly selected compiler without its paired validator.
    # The runtime is optional; register the negative test only when the SDK
    # matching the discovered DXC headers supplies the compiler DLL.
    if(CARTO_DXC_INCLUDE_DIR)
        get_filename_component(CARTO_DXC_TEST_VERSION_DIR "${CARTO_DXC_INCLUDE_DIR}" DIRECTORY)
        get_filename_component(CARTO_DXC_TEST_VERSION "${CARTO_DXC_TEST_VERSION_DIR}" NAME)
        get_filename_component(CARTO_DXC_TEST_INCLUDE_DIR "${CARTO_DXC_TEST_VERSION_DIR}" DIRECTORY)
        get_filename_component(CARTO_DXC_TEST_SDK_ROOT "${CARTO_DXC_TEST_INCLUDE_DIR}" DIRECTORY)
        set(CARTO_DXC_TEST_COMPILER "${CARTO_DXC_TEST_SDK_ROOT}/bin/${CARTO_DXC_TEST_VERSION}/x64/dxcompiler.dll")
        if(EXISTS "${CARTO_DXC_TEST_COMPILER}")
            add_test(NAME cartographer_dxc_missing_validator_tests
                COMMAND ${CMAKE_COMMAND}
                    "-DCARTO_DXC_TEST_COMPILER=${CARTO_DXC_TEST_COMPILER}"
                    "-DCARTO_DXC_TEST_EXECUTABLE=$<TARGET_FILE:cartographer_authoring_shader_compile_tests>"
                    "-DCARTO_DXC_TEST_DIRECTORY=${CARTO_TEST_TEMP_ROOT}/dxc-without-validator"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/run_dxc_missing_validator_test.cmake")
            set_tests_properties(cartographer_dxc_missing_validator_tests PROPERTIES TIMEOUT 120)
        endif()
    endif()
    add_executable(cartographer_builtin_shader_cache_tests builtin_shader_cache_tests.cpp)
    target_link_libraries(cartographer_builtin_shader_cache_tests PRIVATE carto_d3d12)
    target_include_directories(cartographer_builtin_shader_cache_tests PRIVATE "${PROJECT_BINARY_DIR}/libs/d3d12/generated")
    carto_target(cartographer_builtin_shader_cache_tests)
    add_test(NAME cartographer_builtin_shader_cache_tests COMMAND cartographer_builtin_shader_cache_tests)
    add_executable(cartographer_authoring_temporal_preparation_tests authoring_temporal_preparation_tests.cpp)
    target_link_libraries(cartographer_authoring_temporal_preparation_tests PRIVATE carto_d3d12_viewport)
    carto_target(cartographer_authoring_temporal_preparation_tests)
    add_test(NAME cartographer_authoring_temporal_preparation_tests COMMAND cartographer_authoring_temporal_preparation_tests)
    add_executable(cartographer_authoring_temporal_native_tests authoring_temporal_native_tests.cpp)
    target_link_libraries(cartographer_authoring_temporal_native_tests PRIVATE carto_d3d12_viewport)
    carto_target(cartographer_authoring_temporal_native_tests)
    add_test(NAME cartographer_authoring_temporal_native_tests COMMAND cartographer_authoring_temporal_native_tests)
    set_tests_properties(cartographer_authoring_temporal_native_tests PROPERTIES TIMEOUT 180 LABELS "GPU")
    add_executable(cartographer_authoring_temporal_gpu_tests authoring_temporal_gpu_tests.cpp)
    target_link_libraries(cartographer_authoring_temporal_gpu_tests PRIVATE carto_d3d12_viewport)
    carto_target(cartographer_authoring_temporal_gpu_tests)
    add_test(NAME cartographer_authoring_temporal_gpu_tests COMMAND cartographer_authoring_temporal_gpu_tests)
    set_tests_properties(cartographer_authoring_temporal_gpu_tests PROPERTIES TIMEOUT 90 LABELS "GPU")
endif()
if(CARTO_ENABLE_D3D12)
    add_executable(cartographer_authoring_gpu_viewport_benchmark authoring_gpu_viewport_benchmark.cpp)
    target_link_libraries(cartographer_authoring_gpu_viewport_benchmark PRIVATE carto_d3d12_viewport)
    carto_target(cartographer_authoring_gpu_viewport_benchmark)
endif()

add_executable(cartographer_surface_library_tests surface_library_tests.cpp)
target_link_libraries(cartographer_surface_library_tests PRIVATE carto_io carto_application)
carto_target(cartographer_surface_library_tests)
add_test(NAME cartographer_surface_library_tests COMMAND cartographer_surface_library_tests)

# Ensure the shipped starter library stays within the actual material-import profile.
add_executable(cartographer_starter_material_library_tests starter_material_library_smoke.cpp)
target_link_libraries(cartographer_starter_material_library_tests PRIVATE carto_io carto_application)
carto_target(cartographer_starter_material_library_tests)
add_test(NAME cartographer_starter_material_library_tests
    COMMAND cartographer_starter_material_library_tests
            "${CMAKE_SOURCE_DIR}/examples/material-libraries/starter-surfaces.gltf")

add_executable(cartographer_sculpt_export_tests sculpt_export_tests.cpp)
target_link_libraries(cartographer_sculpt_export_tests PRIVATE carto_application)
carto_target(cartographer_sculpt_export_tests)
add_test(NAME cartographer_sculpt_export_tests COMMAND cartographer_sculpt_export_tests)

add_executable(cartographer_sculpt_gltf_export_tests sculpt_gltf_export_tests.cpp)
target_link_libraries(cartographer_sculpt_gltf_export_tests PRIVATE carto_application carto_ui)
carto_target(cartographer_sculpt_gltf_export_tests)
add_test(NAME cartographer_sculpt_gltf_export_tests COMMAND cartographer_sculpt_gltf_export_tests)

# Strict float PFM round trip: values above one and malformed payloads.
add_executable(cartographer_linear_pfm_tests linear_pfm_tests.cpp)
target_include_directories(cartographer_linear_pfm_tests PRIVATE "${PROJECT_SOURCE_DIR}")
target_link_libraries(cartographer_linear_pfm_tests PRIVATE carto_assets)
carto_target(cartographer_linear_pfm_tests)
add_test(NAME cartographer_linear_pfm_tests COMMAND cartographer_linear_pfm_tests)

# Project text uses shortest exact doubles; reload is bit-identical.
add_executable(cartographer_project_number_format_tests project_number_format_tests.cpp)
target_link_libraries(cartographer_project_number_format_tests PRIVATE carto_application)
carto_target(cartographer_project_number_format_tests)
add_test(NAME cartographer_project_number_format_tests COMMAND cartographer_project_number_format_tests)

# Extended-sequential (SOF1) 8/12-bit JPEG entropy admission.
add_executable(cartographer_jpeg_entropy_coverage_tests jpeg_entropy_coverage_tests.cpp)
target_link_libraries(cartographer_jpeg_entropy_coverage_tests PRIVATE carto_assets)
carto_target(cartographer_jpeg_entropy_coverage_tests)
add_test(NAME cartographer_jpeg_entropy_coverage_tests COMMAND cartographer_jpeg_entropy_coverage_tests)

# Source registry reimport planning budgets.
add_executable(cartographer_source_registry_budget_tests source_registry_budget_tests.cpp)
target_link_libraries(cartographer_source_registry_budget_tests PRIVATE carto_assets)
carto_target(cartographer_source_registry_budget_tests)
add_test(NAME cartographer_source_registry_budget_tests COMMAND cartographer_source_registry_budget_tests)
add_executable(carto_sprint3_texture_coverage texture_coverage_sprint3_tests.cpp)
target_link_libraries(carto_sprint3_texture_coverage PRIVATE carto_assets)
carto_target(carto_sprint3_texture_coverage)
add_test(NAME carto_sprint3_texture_coverage COMMAND carto_sprint3_texture_coverage)


add_executable(carto_sprint3_registry_budget source_registry_budget_sprint3_tests.cpp)
target_link_libraries(carto_sprint3_registry_budget PRIVATE carto_assets)
carto_target(carto_sprint3_registry_budget)
add_test(NAME carto_sprint3_registry_budget COMMAND carto_sprint3_registry_budget)

add_executable(cartographer_authoring_viewport_budget_tests authoring_viewport_budget_tests.cpp)
target_link_libraries(cartographer_authoring_viewport_budget_tests PRIVATE carto_production)
carto_target(cartographer_authoring_viewport_budget_tests)
add_test(NAME cartographer_authoring_viewport_budget_tests COMMAND cartographer_authoring_viewport_budget_tests)

if(CARTO_ENABLE_D3D12)
    add_executable(cartographer_authoring_native_4k_tests authoring_native_4k_tests.cpp)
    target_link_libraries(cartographer_authoring_native_4k_tests PRIVATE carto_d3d12_viewport)
    carto_target(cartographer_authoring_native_4k_tests)
    add_test(NAME cartographer_authoring_native_4k_tests COMMAND cartographer_authoring_native_4k_tests)
    set_tests_properties(cartographer_authoring_native_4k_tests PROPERTIES TIMEOUT 120 LABELS "GPU")
    add_executable(cartographer_authoring_gpu_4k_texture_tests authoring_gpu_4k_texture_tests.cpp)
    target_link_libraries(cartographer_authoring_gpu_4k_texture_tests PRIVATE carto_d3d12_viewport)
    carto_target(cartographer_authoring_gpu_4k_texture_tests)
    add_test(NAME cartographer_authoring_gpu_4k_texture_tests COMMAND cartographer_authoring_gpu_4k_texture_tests)
    set_tests_properties(cartographer_authoring_gpu_4k_texture_tests PROPERTIES TIMEOUT 600 LABELS "GPU")
endif()

add_executable(carto_sprint4_wic_admission texture_wic_admission_sprint4_tests.cpp)
target_link_libraries(carto_sprint4_wic_admission PRIVATE carto_assets)
carto_target(carto_sprint4_wic_admission)
add_test(NAME carto_sprint4_wic_admission COMMAND carto_sprint4_wic_admission)
add_executable(carto_sprint4_textured_lifecycle textured_scene_lifecycle_sprint4_tests.cpp)
target_link_libraries(carto_sprint4_textured_lifecycle PRIVATE carto_application)
carto_target(carto_sprint4_textured_lifecycle)
add_test(NAME carto_sprint4_textured_lifecycle COMMAND carto_sprint4_textured_lifecycle)
add_executable(cartographer_texturing_workflow_tests texturing_workflow_tests.cpp)
target_link_libraries(cartographer_texturing_workflow_tests PRIVATE carto_ui carto_io carto_application carto_production)
target_compile_definitions(cartographer_texturing_workflow_tests PRIVATE CARTO_SOURCE_ROOT="${PROJECT_SOURCE_DIR}")
carto_target(cartographer_texturing_workflow_tests)
add_test(NAME cartographer_texturing_workflow_tests COMMAND cartographer_texturing_workflow_tests "${CMAKE_CURRENT_BINARY_DIR}/texturing-evidence")

add_executable(cartographer_project_packed_attributes_tests project_packed_attributes_tests.cpp)
target_link_libraries(cartographer_project_packed_attributes_tests PRIVATE carto_application)
carto_target(cartographer_project_packed_attributes_tests)
add_test(NAME cartographer_project_packed_attributes_tests COMMAND cartographer_project_packed_attributes_tests)

# CPU-only authored direct-light reference, independent of device availability.
add_executable(cartographer_authored_anisotropy_reference_tests authored_anisotropy_reference_tests.cpp)
target_link_libraries(cartographer_authored_anisotropy_reference_tests PRIVATE carto_core)
target_include_directories(cartographer_authored_anisotropy_reference_tests PRIVATE "${PROJECT_SOURCE_DIR}/libs/d3d12/include")
carto_target(cartographer_authored_anisotropy_reference_tests)
add_test(NAME cartographer_authored_anisotropy_reference_tests COMMAND cartographer_authored_anisotropy_reference_tests)

if(CARTO_ENABLE_D3D12)
    add_executable(cartographer_authored_anisotropy_gpu_tests authored_anisotropy_gpu_tests.cpp)
    target_link_libraries(cartographer_authored_anisotropy_gpu_tests PRIVATE carto_d3d12)
    target_compile_definitions(cartographer_authored_anisotropy_gpu_tests PRIVATE CARTO_D3D12_SHADER_DIR="${PROJECT_SOURCE_DIR}/libs/d3d12/shaders")
    carto_target(cartographer_authored_anisotropy_gpu_tests)
    add_test(NAME cartographer_authored_anisotropy_gpu_tests COMMAND cartographer_authored_anisotropy_gpu_tests)
endif()

add_executable(cartographer_geo_interchange_tests geo_interchange_tests.cpp)
target_link_libraries(cartographer_geo_interchange_tests PRIVATE carto_geo_interchange)
carto_target(cartographer_geo_interchange_tests)
add_test(NAME cartographer_geo_interchange_tests COMMAND cartographer_geo_interchange_tests)
