cmake_minimum_required(VERSION 3.16)

project(stackchan_firmware_tests LANGUAGES C CXX)

enable_testing()

find_package(Threads REQUIRED)
foreach(test_name IN ITEMS openai_capture_test openai_tool_dispatch_test)
    add_executable(${test_name} ${test_name}.cpp)
    target_include_directories(${test_name} PRIVATE ../main)
    target_compile_features(${test_name} PRIVATE cxx_std_17)
    target_link_libraries(${test_name} PRIVATE Threads::Threads)
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()

add_executable(reminder_test reminder_test.cpp ../main/apps/common/reminder/reminder.cpp)
target_include_directories(reminder_test PRIVATE ../main)
target_compile_features(reminder_test PRIVATE cxx_std_17)
target_link_libraries(reminder_test PRIVATE Threads::Threads)
add_test(NAME reminder_test COMMAND reminder_test)

add_executable(head_touch_debounce_test head_touch_debounce_test.cpp)
target_include_directories(head_touch_debounce_test PRIVATE ../main)
target_compile_features(head_touch_debounce_test PRIVATE cxx_std_17)
add_test(NAME head_touch_debounce_test COMMAND head_touch_debounce_test)

add_executable(avatar_pack_test avatar_pack_test.cpp ../main/stackchan/avatar/skins/sd/pack.cpp)
target_include_directories(avatar_pack_test PRIVATE ../main)
target_compile_features(avatar_pack_test PRIVATE cxx_std_17)
add_test(NAME avatar_pack_test COMMAND avatar_pack_test)

# For headless display tests, configure with -DLVGL_SOURCE_DIR="$PWD/managed_components/lvgl__lvgl".
set(LVGL_SOURCE_DIR "" CACHE PATH "LVGL 9.5 source directory for display tests")
set(SMOOTH_UI_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../components/smooth_ui_toolkit/src" CACHE PATH "Smooth UI src")
if(LVGL_SOURCE_DIR)
    set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "")
    set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "")
    set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "")
    add_subdirectory("${LVGL_SOURCE_DIR}" lvgl EXCLUDE_FROM_ALL)
    add_executable(speech_bubble_test speech_bubble_test.cpp)
    add_executable(sd_avatar_test sd_avatar_test.cpp
        ../main/stackchan/avatar/skins/sd/sd_avatar.cpp
        ../main/stackchan/avatar/skins/sd/pack.cpp
        ../main/stackchan/avatar/skins/default/default.cpp
        ../main/stackchan/avatar/skins/default/eyes.cpp
        ../main/stackchan/avatar/skins/default/mouth.cpp)
    target_include_directories(sd_avatar_test PRIVATE wake_stubs)
    foreach(target IN ITEMS speech_bubble_test sd_avatar_test)
        target_sources(${target} PRIVATE
            ../main/stackchan/avatar/skins/default/speech_bubble.cpp
            ../main/stackchan/avatar/skins/default/assets/default_bubble_arrow.c)
        target_include_directories(${target} PRIVATE ../main "${SMOOTH_UI_SOURCE_DIR}" "${SMOOTH_UI_SOURCE_DIR}/lvgl")
        target_compile_features(${target} PRIVATE cxx_std_17)
        target_link_libraries(${target} PRIVATE lvgl::lvgl)
    endforeach()
    add_test(NAME speech_bubble_test COMMAND speech_bubble_test)
    add_test(NAME sd_avatar_test COMMAND sd_avatar_test)
    set_tests_properties(speech_bubble_test sd_avatar_test PROPERTIES TIMEOUT 15)
endif()

add_executable(prompt_store_test prompt_store_test.cpp ../main/hal/prompt_store.cpp)
target_include_directories(prompt_store_test PRIVATE ../main)
target_compile_features(prompt_store_test PRIVATE cxx_std_17)
add_test(NAME prompt_store_test COMMAND $<TARGET_FILE:prompt_store_test>)

add_executable(wake_upload_test wake_upload_test.cpp ../main/hal/local_wake.cpp ../main/hal/prompt_store.cpp
    ../main/hal/local_wake_sd.cpp ../main/hal/local_wake_store.cpp)
target_include_directories(wake_upload_test PRIVATE ../main wake_stubs)
target_compile_features(wake_upload_test PRIVATE cxx_std_17)
add_test(NAME wake_upload_test COMMAND $<TARGET_FILE:wake_upload_test>)

add_executable(wake_noise_test wake_noise_test.cpp)
target_include_directories(wake_noise_test PRIVATE ../main)
target_compile_features(wake_noise_test PRIVATE cxx_std_17)
add_test(NAME wake_noise_test COMMAND $<TARGET_FILE:wake_noise_test>)

add_executable(wake_leds_test wake_leds_test.cpp)
target_include_directories(wake_leds_test PRIVATE ../main)
target_compile_features(wake_leds_test PRIVATE cxx_std_17)
add_test(NAME wake_leds_test COMMAND $<TARGET_FILE:wake_leds_test>)

add_executable(wake_phrase_test wake_phrase_test.cpp)
target_include_directories(wake_phrase_test PRIVATE ../main)
target_compile_features(wake_phrase_test PRIVATE cxx_std_17)
add_test(NAME wake_phrase_test COMMAND $<TARGET_FILE:wake_phrase_test>)

add_executable(wake_replay wake_replay.cpp ../main/hal/local_wake.cpp)
target_include_directories(wake_replay PRIVATE ../main)
target_compile_features(wake_replay PRIVATE cxx_std_17)

add_executable(app_visibility_test app_visibility_test.cpp)
target_include_directories(app_visibility_test PRIVATE ../main)
target_compile_features(app_visibility_test PRIVATE cxx_std_17)
add_test(NAME app_visibility_test COMMAND $<TARGET_FILE:app_visibility_test>)

add_executable(openai_endpoint_test openai_endpoint_test.cpp)
target_include_directories(openai_endpoint_test PRIVATE ../main)
target_compile_features(openai_endpoint_test PRIVATE cxx_std_17)
add_test(NAME openai_endpoint_test COMMAND $<TARGET_FILE:openai_endpoint_test>)

# Optional host build against the same Mbed TLS major version as ESP-IDF 6.1.
set(MBEDTLS_SOURCE_DIR "" CACHE PATH "Extracted Mbed TLS 4.1 release archive")
if(MBEDTLS_SOURCE_DIR)
    set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
    set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(GEN_FILES OFF CACHE BOOL "" FORCE)
    add_subdirectory("${MBEDTLS_SOURCE_DIR}" mbedtls EXCLUDE_FROM_ALL)
    add_executable(admin_security_test admin_security_test.cpp ../main/hal/admin_security.cpp)
    target_include_directories(admin_security_test PRIVATE ../main)
    target_compile_features(admin_security_test PRIVATE cxx_std_17)
    target_link_libraries(admin_security_test PRIVATE mbedx509 tfpsacrypto)
    if(WIN32)
        target_link_libraries(admin_security_test PRIVATE bcrypt ws2_32)
    endif()
    add_test(NAME admin_security_test COMMAND $<TARGET_FILE:admin_security_test>)
    foreach(part IN ITEMS cipher key)
        set(test_name backup_${part}_test)
        add_executable(${test_name} ${test_name}.cpp ../main/hal/backup_${part}.cpp)
        target_include_directories(${test_name} PRIVATE ../main key_stubs)
        target_compile_features(${test_name} PRIVATE cxx_std_17)
        target_link_libraries(${test_name} PRIVATE tfpsacrypto)
        if(WIN32)
            target_link_libraries(${test_name} PRIVATE bcrypt ws2_32)
        endif()
        add_test(NAME ${test_name} COMMAND ${test_name})
    endforeach()
endif()

add_executable(motion_math_test
    motion_math_test.cpp
    ../main/stackchan/motion/motion_math.cpp
)

target_include_directories(motion_math_test PRIVATE
    ../main
)

target_compile_features(motion_math_test PRIVATE cxx_std_17)

add_test(NAME motion_math_test COMMAND $<TARGET_FILE:motion_math_test>)

add_executable(idle_camera_motion_test
    idle_camera_motion_test.cpp
    ../main/hal/idle_camera_motion.cpp
)

target_include_directories(idle_camera_motion_test PRIVATE
    ../main
)

target_compile_features(idle_camera_motion_test PRIVATE cxx_std_17)

add_test(NAME idle_camera_motion_test COMMAND $<TARGET_FILE:idle_camera_motion_test>)

set(CJSON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../managed_components/espressif__cjson/cJSON" CACHE PATH "Directory containing cJSON.c and cJSON.h")
if(NOT EXISTS "${CJSON_DIR}/cJSON.c")
    message(FATAL_ERROR "Set CJSON_DIR to cJSON 1.7.19 source directory, or run idf.py reconfigure first")
endif()
target_sources(reminder_test PRIVATE "${CJSON_DIR}/cJSON.c")
target_include_directories(reminder_test PRIVATE "${CJSON_DIR}")
add_executable(openai_web_search_test openai_web_search_test.cpp
    ../main/hal/openai_web_search.cpp "${CJSON_DIR}/cJSON.c")
target_include_directories(openai_web_search_test PRIVATE ../main/hal "${CJSON_DIR}")
target_compile_features(openai_web_search_test PRIVATE cxx_std_17)
add_test(NAME openai_web_search_test COMMAND $<TARGET_FILE:openai_web_search_test>)

add_executable(openai_prompt_test openai_prompt_test.cpp
    ../main/hal/openai_prompt.cpp "${CJSON_DIR}/cJSON.c")
target_include_directories(openai_prompt_test PRIVATE ../main/hal "${CJSON_DIR}")
target_compile_features(openai_prompt_test PRIVATE cxx_std_17)
add_test(NAME openai_prompt_test COMMAND openai_prompt_test)

add_executable(openai_conversation_test openai_conversation_test.cpp
    ../main/hal/openai_conversation.cpp "${CJSON_DIR}/cJSON.c")
target_include_directories(openai_conversation_test PRIVATE ../main/hal "${CJSON_DIR}")
target_compile_features(openai_conversation_test PRIVATE cxx_std_17)
add_test(NAME openai_conversation_test COMMAND openai_conversation_test)

add_executable(openai_identity_test openai_identity_test.cpp ../main/hal/openai_identity.cpp)
target_include_directories(openai_identity_test PRIVATE ../main/hal)
target_compile_features(openai_identity_test PRIVATE cxx_std_17)
add_test(NAME openai_identity_test COMMAND openai_identity_test)

add_executable(openai_speech_test openai_speech_test.cpp
    ../main/hal/openai_speech.cpp "${CJSON_DIR}/cJSON.c")
target_include_directories(openai_speech_test PRIVATE ../main/hal "${CJSON_DIR}")
target_compile_features(openai_speech_test PRIVATE cxx_std_17)
add_test(NAME openai_speech_test COMMAND openai_speech_test)

if(MBEDTLS_SOURCE_DIR)
    add_library(backup_test_support STATIC
        ../main/hal/admin_security.cpp ../main/hal/backup_cipher.cpp
        ../main/hal/backup_codec.cpp ../main/hal/backup_store.cpp ../main/hal/prompt_store.cpp "${CJSON_DIR}/cJSON.c")
    target_include_directories(backup_test_support PUBLIC ../main "${CJSON_DIR}")
    target_compile_features(backup_test_support PUBLIC cxx_std_17)
    target_link_libraries(backup_test_support PUBLIC mbedx509 tfpsacrypto)
    if(WIN32)
        target_link_libraries(backup_test_support PUBLIC bcrypt ws2_32)
    endif()
    foreach(part IN ITEMS codec store)
        set(test_name backup_${part}_test)
        add_executable(${test_name} ${test_name}.cpp)
        target_link_libraries(${test_name} PRIVATE backup_test_support)
        add_test(NAME ${test_name} COMMAND ${test_name})
    endforeach()

    add_executable(recap_store_test recap_store_test.cpp ../main/hal/recap_store.cpp)
    target_include_directories(recap_store_test PRIVATE ../main/hal)
    target_link_libraries(recap_store_test PRIVATE backup_test_support)
    add_test(NAME recap_store_test COMMAND recap_store_test)
    add_executable(reminder_store_test reminder_store_test.cpp ../main/hal/reminder_store.cpp
        ../main/apps/common/reminder/reminder.cpp ../main/hal/openai_prompt.cpp)
    target_include_directories(reminder_store_test PRIVATE ../main/hal)
    target_link_libraries(reminder_store_test PRIVATE backup_test_support Threads::Threads)
    add_test(NAME reminder_store_test COMMAND reminder_store_test)
endif()

add_executable(robot_dance_beat_test
    robot_dance_beat_test.cpp
)

target_include_directories(robot_dance_beat_test PRIVATE
    ../main
)

target_compile_features(robot_dance_beat_test PRIVATE cxx_std_17)

add_test(NAME robot_dance_beat_test COMMAND $<TARGET_FILE:robot_dance_beat_test>)
