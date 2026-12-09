find_package(Threads REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

add_executable(microphone_notification_tests MicrophoneNotificationTests.cpp)
target_include_directories(microphone_notification_tests PRIVATE ../src)
target_link_libraries(microphone_notification_tests PRIVATE Threads::Threads)
add_test(NAME microphone_notifications COMMAND microphone_notification_tests)

add_library(microphone_test_audio STATIC
    ../src/audio/AutomaticGainControl.cpp
    ../src/audio/VirtualMicrophone.cpp
    ../src/pulseaudio/PulseAudioClient.cpp
)
target_include_directories(microphone_test_audio PUBLIC ../src ${PULSEAUDIO_INCLUDE_DIRS})
target_link_libraries(microphone_test_audio PUBLIC ${PULSEAUDIO_LIBRARIES} Threads::Threads)

add_executable(microphone_state_tests MicrophoneStateTests.cpp
    ../src/audio/PairMicrophones.cpp
    ../src/settings/SettingsService.cpp
)
target_link_libraries(microphone_state_tests PRIVATE microphone_test_audio tomlplusplus::tomlplusplus)
add_test(NAME microphone_state COMMAND microphone_state_tests)
set_tests_properties(microphone_notifications microphone_state PROPERTIES TIMEOUT 15)

add_executable(native_pulse_source_driver NativePulseSourceDriver.cpp)
target_link_libraries(native_pulse_source_driver PRIVATE microphone_test_audio)
add_test(NAME native_pulse_restart
    COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/native-pulse-restart.py
            $<TARGET_FILE:native_pulse_source_driver>)
set_tests_properties(native_pulse_restart PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 65)
