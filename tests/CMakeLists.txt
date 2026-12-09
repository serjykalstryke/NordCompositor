find_package(GTest)
if(NOT GTest_FOUND)
    message(FATAL_ERROR "BUILD_TESTING=ON needs GoogleTest (Debian: libgtest-dev)")
endif()
pkg_check_modules(WaylandClient REQUIRED IMPORTED_TARGET wayland-client)

add_library(nord-test-loop STATIC loop_test_util.cpp)
target_link_libraries(nord-test-loop PUBLIC nord-core)

# nord_add_test(name libraries...)
function(nord_add_test name)
    add_executable(${name} ${name}.cpp gtest_toolkit_main.cpp)
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(${name} PRIVATE GTest::gtest nord-core nord-test-loop
        ${ARGN})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

nord_add_test(main_loop_test nord-toolkit-host)
nord_add_test(core_test)
target_sources(core_test PRIVATE ${PROJECT_SOURCE_DIR}/src/core/compositor_options.cpp)
target_compile_definitions(core_test PRIVATE
    CUTEFISH_PORTAL_BACKEND="${CMAKE_INSTALL_FULL_LIBEXECDIR}/xdg-desktop-portal-cutefish"
    CUTEFISH_SCREEN_RECORDER="${CMAKE_INSTALL_FULL_LIBEXECDIR}/cutefish-screenrecorder"
    CUTEFISH_BINDIR="${CMAKE_INSTALL_FULL_BINDIR}")

nord_add_test(image_capture_test nord-compositor-core nord-session PkgConfig::WaylandClient)
nord_add_test(serial_tracker_test nord-wayland-core)
nord_add_test(client_tracker_test nord-wayland-core)
nord_add_test(wayland_server_test nord-wayland-core PkgConfig::WaylandClient)
nord_add_test(scene_test nord-scene)
nord_add_test(shm_pool_test nord-compositor-core)
nord_add_test(buffer_test nord-compositor-core)
nord_add_test(surface_test nord-compositor-core)
nord_add_test(wayland_protocol_test nord-compositor-core nord-wayland-dmabuf
    PkgConfig::WaylandClient)
nord_add_test(xkb_tracker_test nord-input)
nord_add_test(key_translator_test nord-input)
nord_add_test(input_test nord-input)
nord_add_test(vt_switch_test nord-input)
nord_add_test(computer_control_test nord-computer-control)
nord_add_test(remembered_apps_test nord-computer-control)
nord_add_test(touch_test nord-input)
foreach(test pointer_acceleration_test touchpad_click_test)
    add_executable(${test} ${test}.cpp)
    target_link_libraries(${test} PRIVATE nord-mouse-settings GTest::gtest_main)
    add_test(NAME ${test} COMMAND ${test})
endforeach()
add_executable(mouse_settings_test mouse_settings_test.cpp)
target_include_directories(mouse_settings_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(mouse_settings_test PRIVATE nord-mouse-settings GTest::gtest_main)
add_test(NAME mouse_settings_test COMMAND mouse_settings_test)
add_executable(touchpad_settings_test touchpad_settings_test.cpp)
target_include_directories(touchpad_settings_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(touchpad_settings_test PRIVATE nord-mouse-settings GTest::gtest_main)
add_test(NAME touchpad_settings_test COMMAND touchpad_settings_test)
add_executable(touchscreen_settings_test touchscreen_settings_test.cpp)
target_include_directories(touchscreen_settings_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(touchscreen_settings_test PRIVATE nord-mouse-settings GTest::gtest_main)
add_test(NAME touchscreen_settings_test COMMAND touchscreen_settings_test)
add_executable(keyboard_settings_test keyboard_settings_test.cpp)
target_include_directories(keyboard_settings_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(keyboard_settings_test PRIVATE nord-keyboard-settings GTest::gtest_main)
add_test(NAME keyboard_settings_test COMMAND keyboard_settings_test)
nord_add_test(drm_selection_test nord-backend)
nord_add_test(drm_properties_test nord-backend)
nord_add_test(drm_configuration_planner_test nord-fake-drm)
nord_add_test(drm_multi_device_planner_test nord-backend)
nord_add_test(drm_hotplug_monitor_test nord-backend)
nord_add_test(gpu_boost_policy_test nord-backend)
nord_add_test(libseat_session_test nord-backend)

add_executable(cutefish-shm-demo manual/shm_client.cpp)
target_link_libraries(cutefish-shm-demo PRIVATE PkgConfig::WaylandClient)

nord_add_test(sub_surface_test nord-compositor-core)
nord_add_test(wm_test nord-wm)
nord_add_test(subsurface_output_protocol_test nord-compositor-core PkgConfig::WaylandClient)
nord_add_test(seat_protocol_test nord-wayland-input nord-wm
    PkgConfig::WaylandClient PkgConfig::Xkbcommon)
nord_add_test(xdg_positioner_test nord-wayland-shell)
nord_add_test(shell_surface_test nord-decoration)
nord_add_test(decoration_test nord-decoration)
nord_add_test(text_test nord-decoration PkgConfig::TitleText)
nord_add_test(xdg_shell_protocol_test nord-wayland-shell nord-wayland-input
    nord-wayland-private-shell PkgConfig::WaylandClient)
nord_add_test(status_item_protocol_test nord-wayland-shell nord-wayland-input
    PkgConfig::WaylandClient)
nord_add_test(main_menu_protocol_test nord-wayland-shell nord-wayland-input
    PkgConfig::WaylandClient)
nord_add_test(gtk_shell_protocol_test nord-wayland-shell PkgConfig::WaylandClient)
nord_add_test(protocol_binding_test nord-wayland-globals PkgConfig::WaylandClient)
set_tests_properties(protocol_binding_test PROPERTIES TIMEOUT 60)
# CUTEFISH_LIBFUZZER needs clang.
option(CUTEFISH_LIBFUZZER "Build protocol_fuzzer for libFuzzer" OFF)
add_executable(protocol_fuzzer protocol_fuzzer.cpp)
target_include_directories(protocol_fuzzer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(protocol_fuzzer PRIVATE nord-wayland-globals PkgConfig::WaylandClient)
if(CUTEFISH_LIBFUZZER)
    target_compile_definitions(protocol_fuzzer PRIVATE CUTEFISH_LIBFUZZER)
    target_compile_options(protocol_fuzzer PRIVATE -fsanitize=fuzzer,address)
    target_link_options(protocol_fuzzer PRIVATE -fsanitize=fuzzer,address)
else()
    add_test(NAME protocol_fuzzer COMMAND protocol_fuzzer)
    set_tests_properties(protocol_fuzzer PROPERTIES TIMEOUT 300)
endif()
nord_add_test(xdg_foreign_protocol_test nord-wayland-shell nord-wayland-input
    PkgConfig::WaylandClient)
nord_add_test(xdg_toplevel_drag_protocol_test nord-wayland-shell nord-wayland-input
    PkgConfig::WaylandClient)
nord_add_test(foreign_toplevel_list_test nord-wayland-private-shell nord-input
    nord-compositor-core PkgConfig::WaylandClient)
nord_add_test(private_shell_protocol_test nord-wayland-private-shell
    nord-wayland-shell nord-wayland-input PkgConfig::WaylandClient)
nord_add_test(work_area_test nord-wm)
nord_add_test(dock_layout_test nord-wm)
nord_add_test(session_lock_test nord-session nord-wm nord-scene nord-decoration)
nord_add_test(accelerator_test nord-accelerators nord-session nord-wm
    nord-scene)
nord_add_test(xdg_decoration_protocol_test nord-wayland-shell nord-wayland-input
    nord-decoration PkgConfig::WaylandClient)
add_executable(cutefish-subsurface-demo manual/subsurface_client.cpp)
target_link_libraries(cutefish-subsurface-demo PRIVATE PkgConfig::WaylandClient)

add_executable(cutefish-xdg-demo manual/xdg_client.cpp)
target_link_libraries(cutefish-xdg-demo PRIVATE PkgConfig::WaylandClient nord-protocols)

add_executable(cutefish-decoration-demo manual/decoration_client.cpp)
target_link_libraries(cutefish-decoration-demo
    PRIVATE PkgConfig::WaylandClient nord-protocols)

add_executable(cutefish-shell-session-launcher manual/shell_session_launcher.cpp)

add_executable(cutefish-input-demo manual/input_client.cpp)
target_link_libraries(cutefish-input-demo PRIVATE PkgConfig::WaylandClient PkgConfig::Xkbcommon)
target_compile_definitions(subsurface_output_protocol_test PRIVATE
    SUBSURFACE_DEMO_PATH="$<TARGET_FILE:cutefish-subsurface-demo>")
add_dependencies(subsurface_output_protocol_test cutefish-subsurface-demo)

nord_add_test(output_scheduler_test nord-output-scheduler nord-compositor-core nord-decoration)

nord_add_test(clipboard_protocol_test nord-wayland-input PkgConfig::WaylandClient)
set_tests_properties(clipboard_protocol_test PROPERTIES TIMEOUT 30)

nord_add_test(selection_test nord-input)

nord_add_test(dmabuf_test nord-wayland-dmabuf nord-compositor-core
    PkgConfig::WaylandClient PkgConfig::Libdrm)

nord_add_test(shadow_test nord-decoration)
nord_add_test(shadow_controller_test nord-decoration)
nord_add_test(shadow_pixel_test nord-decoration nord-render)
set_tests_properties(shadow_pixel_test PROPERTIES ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")

nord_add_test(motion_test nord-scene)
nord_add_test(window_animation_test nord-scene)
nord_add_test(screen_transition_node_test nord-scene)
nord_add_test(desk_switch_node_test nord-scene)
nord_add_test(desks_test nord-wm)
nord_add_test(overview_layout_test nord-wm)
nord_add_test(overview_node_test nord-scene)
nord_add_test(overview_test nord-wm)
nord_add_test(show_desktop_test nord-wm)
nord_add_test(hot_corner_test nord-accelerators)
nord_add_test(menu_shortcut_test nord-accelerators)

nord_add_test(cursor_test nord-cursor)
nord_add_test(output_cursor_router_test nord-cursor)

nord_add_test(overlay_candidate_test nord-scene)
nord_add_test(plane_assignment_test nord-backend PkgConfig::Libdrm)
nord_add_test(sync_fence_test nord-sync nord-compositor-core)
nord_add_test(commit_readiness_test nord-sync nord-compositor-core)

add_library(nord-fake-drm STATIC fake_drm_device.cpp fake_drm_device.h)
target_include_directories(nord-fake-drm PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(nord-fake-drm PUBLIC nord-backend PkgConfig::Libdrm)

nord_add_test(scanout_test nord-fake-drm nord-compositor-core)
nord_add_test(hardware_cursor_test nord-fake-drm nord-cursor nord-session)

nord_add_test(window_hints_protocol_test nord-wayland-shell PkgConfig::WaylandClient)
nord_add_test(surface_blur_protocol_test nord-wayland-shell PkgConfig::WaylandClient)

nord_add_test(dnd_protocol_test nord-cursor nord-wayland-input
    nord-wayland-private-shell PkgConfig::WaylandClient)

nord_add_test(data_control_protocol_test nord-wayland-input nord-wayland-private-shell
    nord-wayland-shell PkgConfig::WaylandClient)

nord_add_test(dnd_toolkit_test nord-wayland-input nord-wayland-shell PkgConfig::WaylandClient)
target_compile_definitions(dnd_toolkit_test PRIVATE GTK_DND_CLIENT="${CMAKE_CURRENT_SOURCE_DIR}/dnd/gtk_client.py")
set_tests_properties(dnd_toolkit_test PROPERTIES TIMEOUT 70)

set_tests_properties(private_shell_protocol_test PROPERTIES TIMEOUT 60)

nord_add_test(viewporter_test nord-compositor-core)
nord_add_test(viewporter_protocol_test nord-compositor-core PkgConfig::WaylandClient)
set_tests_properties(viewporter_protocol_test PROPERTIES TIMEOUT 30)
nord_add_test(viewporter_pixel_test nord-compositor-core nord-input nord-render
    PkgConfig::Gbm PkgConfig::Libdrm)
set_tests_properties(viewporter_pixel_test PROPERTIES ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")

nord_add_test(fractional_scale_protocol_test nord-compositor-core PkgConfig::WaylandClient)
set_tests_properties(fractional_scale_protocol_test PROPERTIES TIMEOUT 30)

nord_add_test(fractional_scale_pixel_test nord-compositor-core nord-render)
set_tests_properties(fractional_scale_pixel_test PROPERTIES ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")

nord_add_test(output_scale_test nord-input)
nord_add_test(display_types_test nord-display)
nord_add_test(edid_test nord-display)
nord_add_test(display_preferences_test nord-display)
nord_add_test(recommended_scale_test nord-display)
nord_add_test(display_transform_test nord-display)
nord_add_test(mirror_transform_test nord-display)
nord_add_test(display_layout_test nord-display)
nord_add_test(chromeos_display_layout_test nord-display)
nord_add_test(display_configuration_validator_test nord-display)
nord_add_test(display_manager_test nord-display)
nord_add_test(native_display_delegate_test nord-display)
target_sources(native_display_delegate_test PRIVATE
    fake_native_display_delegate.cpp fake_native_display_delegate.h)
nord_add_test(display_configuration_controller_test nord-display)
target_sources(display_configuration_controller_test PRIVATE
    fake_native_display_delegate.cpp fake_native_display_delegate.h)
nord_add_test(night_light_test nord-display)
nord_add_test(display_config_service_test nord-display-ipc)
target_sources(display_config_service_test PRIVATE
    fake_native_display_delegate.cpp fake_native_display_delegate.h)

nord_add_test(presentation_test nord-compositor-core)
nord_add_test(presentation_protocol_test nord-compositor-core PkgConfig::WaylandClient)
add_executable(cutefish-presentation-client manual/presentation_client.cpp)
target_link_libraries(cutefish-presentation-client PRIVATE nord-protocols PkgConfig::WaylandClient)

nord_add_test(drm_output_test nord-backend nord-compositor-core PkgConfig::WaylandClient)
target_sources(drm_output_test PRIVATE fake_drm_device.cpp)
set_tests_properties(drm_output_test PROPERTIES TIMEOUT 60 ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")

nord_add_test(window_visual_test nord-decoration)
nord_add_test(window_visual_pixel_test nord-decoration nord-render)
set_tests_properties(window_visual_pixel_test PROPERTIES ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")
add_executable(toolkit-resize-client visuals/toolkit_client.cpp)
target_link_libraries(toolkit-resize-client PRIVATE Nord::Toolkit)
# The GTK clients activate portal and gvfs services on the session bus.
nord_add_test(window_visual_toolkit_test nord-wayland-input nord-wayland-shell
    nord-decoration nord-render PkgConfig::WaylandClient)
target_compile_definitions(window_visual_toolkit_test PRIVATE
    TOOLKIT_RESIZE_CLIENT="$<TARGET_FILE:toolkit-resize-client>"
    ELECTRON_VISUAL_CLIENT="${CMAKE_CURRENT_SOURCE_DIR}/visuals/electron_client.js")
add_dependencies(window_visual_toolkit_test toolkit-resize-client)
set_tests_properties(window_visual_toolkit_test PROPERTIES TIMEOUT 70
    ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")

if(CUTEFISH_ENABLE_XWAYLAND)
    nord_add_test(xwayland_test nord-xwayland nord-wayland-shell nord-wayland-input nord-render nord-decoration PkgConfig::WaylandClient)
    add_executable(xwayland-startup-fault manual/xwayland_startup_fault.cpp)
    target_compile_definitions(xwayland_test PRIVATE XWAYLAND_FAULT_PATH="$<TARGET_FILE:xwayland-startup-fault>")
    add_executable(x11-test-client xwayland/x11_client.cpp)
    target_link_libraries(x11-test-client PRIVATE PkgConfig::Xcb)
    target_compile_definitions(xwayland_test PRIVATE X11_TEST_CLIENT="$<TARGET_FILE:x11-test-client>"
        GTK_DND_CLIENT="${CMAKE_CURRENT_SOURCE_DIR}/dnd/gtk_client.py")
    add_dependencies(xwayland_test xwayland-startup-fault x11-test-client)
    set_tests_properties(xwayland_test PROPERTIES TIMEOUT 90 ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")
endif()

nord_add_test(display_runtime_test nord-display-runtime nord-session)

nord_add_test(capture_pixel_test nord-render)
nord_add_test(render_internals_test nord-render PkgConfig::Gbm PkgConfig::Libdrm)
set_tests_properties(render_internals_test PROPERTIES ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")
set_tests_properties(capture_pixel_test PROPERTIES ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")
nord_add_test(desk_switch_pixel_test nord-scene nord-render)
set_tests_properties(desk_switch_pixel_test PROPERTIES ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")
nord_add_test(overview_pixel_test nord-scene nord-render)
set_tests_properties(overview_pixel_test PROPERTIES ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")
nord_add_test(wallpaper_pixel_test nord-scene nord-render)
set_tests_properties(wallpaper_pixel_test PROPERTIES ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")
set_tests_properties(image_capture_test PROPERTIES TIMEOUT 15)


nord_add_test(damage_test nord-compositor-core)
nord_add_test(damage_pixel_test nord-scene nord-render)
set_tests_properties(damage_pixel_test PROPERTIES ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")
nord_add_test(damage_gbm_test nord-scene nord-render PkgConfig::Gbm)
nord_add_test(dmabuf_format_gbm_test nord-render PkgConfig::Gbm)
nord_add_test(capture_dmabuf_gbm_test nord-render PkgConfig::Gbm PkgConfig::Libdrm)

nord_add_test(idle_notify_protocol_test nord-wayland-input PkgConfig::WaylandClient)

nord_add_test(switcher_view_test nord-switcher)
nord_add_test(switcher_gpu_pixel_test nord-switcher nord-render)
set_tests_properties(switcher_gpu_pixel_test PROPERTIES ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")
nord_add_test(screen_saver_service_test nord-session)
nord_add_test(applications_service_test nord-session)

nord_add_test(window_debug_service_test nord-session)

nord_add_test(sleep_lock_test nord-session)

nord_add_test(power_button_test nord-session)

nord_add_test(input_method_protocol_test nord-wayland-input PkgConfig::WaylandClient)
set_tests_properties(input_method_protocol_test PROPERTIES TIMEOUT 45)

add_executable(input_method_settings_test input_method_settings_test.cpp)
target_include_directories(input_method_settings_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(input_method_settings_test PRIVATE nord-input-method-settings
    GTest::gtest_main)
add_test(NAME input_method_settings_test COMMAND input_method_settings_test)

add_executable(input_method_launched_client input_method/launched_client.cpp)
target_link_libraries(input_method_launched_client PRIVATE PkgConfig::WaylandClient)
nord_add_test(input_method_launcher_test nord-wayland-input
    nord-wayland-private-shell PkgConfig::WaylandClient)
target_compile_definitions(input_method_launcher_test PRIVATE
    CUTEFISH_LAUNCHED_CLIENT="$<TARGET_FILE:input_method_launched_client>")
add_dependencies(input_method_launcher_test input_method_launched_client)
set_tests_properties(input_method_launcher_test PROPERTIES TIMEOUT 60)

# Sanitizer builds need a scale of about 5.
set(CUTEFISH_TEST_TIMEOUT_SCALE 1 CACHE STRING "Multiplier for every test's TIMEOUT")
if(NOT CUTEFISH_TEST_TIMEOUT_SCALE EQUAL 1)
    get_directory_property(cutefish_all_tests TESTS)
    foreach(test ${cutefish_all_tests})
        get_test_property(${test} TIMEOUT timeout)
        if(timeout AND NOT timeout STREQUAL "NOTFOUND")
            math(EXPR scaled "${timeout} * ${CUTEFISH_TEST_TIMEOUT_SCALE}")
            set_tests_properties(${test} PROPERTIES TIMEOUT ${scaled})
        endif()
    endforeach()
endif()


# The last test fails when a test left a process behind or ran outside the
# launcher; ctest runs it after every other test, also when only some are
# chosen.
add_test(NAME isolation-start COMMAND ${CUTEFISH_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/isolate.py
    --start ${CUTEFISH_TEST_RECORD})
add_test(NAME isolation-check
    COMMAND ${CUTEFISH_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/isolate.py --check ${CUTEFISH_TEST_RECORD}/writes.log
        --since ${CUTEFISH_TEST_RECORD}/since --ctest ${CMAKE_CTEST_COMMAND} ${CMAKE_BINARY_DIR})
set_tests_properties(isolation-start PROPERTIES FIXTURES_SETUP isolation)
set_tests_properties(isolation-check PROPERTIES FIXTURES_CLEANUP isolation)
foreach(directory ${CMAKE_CURRENT_SOURCE_DIR})
    get_property(tests DIRECTORY ${directory} PROPERTY TESTS)
    list(REMOVE_ITEM tests isolation-start isolation-check)
    set_property(TEST ${tests} DIRECTORY ${directory} APPEND PROPERTY FIXTURES_REQUIRED isolation)
endforeach()
