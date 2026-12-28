# Compile the immutable scene shaders once per source revision. The result
# travels in the binaries; exported games don't need an SDK or sidecar.
add_executable(FuyaBake "${CMAKE_CURRENT_LIST_DIR}/bake_programs.cpp")
target_compile_features(FuyaBake PRIVATE cxx_std_20)
target_compile_options(FuyaBake PRIVATE /utf-8 /W4)
target_link_libraries(FuyaBake PRIVATE d3dcompiler)
set(fuya_scene_codes "${CMAKE_CURRENT_BINARY_DIR}/fuya_scene_codes.inc")
add_custom_command(OUTPUT "${fuya_scene_codes}"
    COMMAND $<TARGET_FILE:FuyaBake> "${fuya_scene_codes}"
    DEPENDS FuyaBake
    COMMENT "Compile and validate spatial shader permutations"
    VERBATIM)
add_custom_target(FuyaSceneShaders DEPENDS "${fuya_scene_codes}")
add_dependencies(fuya_graphics FuyaSceneShaders)
target_include_directories(fuya_graphics PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(fuya_graphics PRIVATE FUYA_COMPILED_SCENE=1)
