cmake_minimum_required(VERSION 3.20)

project(TitanAI
    VERSION 0.2.0
    DESCRIPTION "Lightweight local-first AI assistant for Arch Linux"
    LANGUAGES CXX
)

# Enforce C++20 standard
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Enable Qt Meta-Object Compiler (MOC)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# Export compile commands for IDE code intelligence
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Find Qt6 dependencies
find_package(Qt6 REQUIRED COMPONENTS Core Network Sql DBus Widgets Multimedia MultimediaWidgets TextToSpeech Test)

set(TITANAI_MONITORING_SOURCES
    src/monitoring/system_metrics_collector.cpp
    src/monitoring/gpu_monitor.cpp
    src/monitoring/monitoring_service.cpp
    src/monitoring/ai_performance_advisor.cpp
)

set(TITANAI_PROJECT_ANALYZER_SOURCES
    src/project_analyzer/project_scanner.cpp
    src/project_analyzer/code_analysis.cpp
    src/project_analyzer/project_analyzer.cpp
)

set(TITANAI_GIT_ASSISTANT_SOURCES
    src/git_assistant/git_repository.cpp
    src/git_assistant/git_assistant.cpp
)

set(TITANAI_MEMORY_SOURCES
    src/memory/memory_store.cpp
    src/memory/memory_manager.cpp
)

set(TITANAI_NOTIFICATION_SOURCES
    src/notifications/notification_store.cpp
    src/notifications/notification_manager.cpp
    src/notifications/notification_sources.cpp
)

# Add target executable
add_executable(TitanAI
    src/main.cpp
    resources.qrc
    src/gui/main_window.cpp
    src/gui/notification_page.cpp
    ${TITANAI_NOTIFICATION_SOURCES}
    src/gui/memory_page.cpp
    ${TITANAI_MEMORY_SOURCES}
    src/gui/performance_page.cpp
    src/gui/project_analyzer_page.cpp
    src/gui/git_assistant_page.cpp
    src/gui/workflow_page.cpp
    src/workflow/workflow_engine.cpp
    src/workflow/workflow_service.cpp
    ${TITANAI_GIT_ASSISTANT_SOURCES}
    ${TITANAI_PROJECT_ANALYZER_SOURCES}
    ${TITANAI_MONITORING_SOURCES}
    src/gui/model_dialog.cpp
    src/gui/voice_settings_dialog.cpp
    src/gui/camera_dialog.cpp
    src/agent/agent.cpp
    src/llm/ollama_client.cpp
    src/llm/ollama_manager.cpp
    src/tools/code_fixer.cpp
    src/tools/disk_cleanup.cpp
    src/tools/file_organizer.cpp
    src/tools/package_manager.cpp
    src/tools/system_info.cpp
    src/tools/ui_developer.cpp
    src/tools/update_checker.cpp
    src/voice/audio_capture.cpp
    src/voice/speech_recognizer.cpp
    src/voice/text_to_speech.cpp
    src/voice/voice_engine.cpp
    src/learning/task_tracker.cpp
    src/learning/activity_analyzer.cpp
    src/learning/suggestion_engine.cpp
    src/calendar/calendar_manager.cpp
    src/calendar/notification_manager.cpp
    src/gui/calendar_settings_dialog.cpp
    src/power/power_manager.cpp
    src/agent/chat_history_manager.cpp
    src/gui/chat_history_dialog.cpp
    src/tools/translation_assistant.cpp
    src/tools/web_search.cpp
    src/rag/embedding_client.cpp
    src/rag/text_extractor.cpp
    src/rag/text_chunker.cpp
    src/rag/rag_manager.cpp
    src/gui/knowledge_base_dialog.cpp
    src/gui/translation_dialog.cpp
    src/meeting/meeting_recorder.cpp
    src/gui/meeting_notes_dialog.cpp
    src/terminal/terminal_types.cpp
    src/terminal/command_safety_validator.cpp
    src/terminal/terminal_executor.cpp
    src/terminal/terminal_assistant.cpp
    src/terminal/terminal_history_manager.cpp
    src/automation/automation_types.cpp
    src/automation/desktop_environment_detector.cpp
    src/automation/application_launcher.cpp
    src/automation/automation_policy.cpp
    src/automation/window_manager.cpp
    src/automation/automation_planner.cpp
    src/automation/automation_executor.cpp
    src/automation/automation_history_manager.cpp
    src/gui/terminal_page.cpp
    src/gui/desktop_automation_page.cpp
)

# Enable compiler warnings
if(MSVC)
    target_compile_options(TitanAI PRIVATE /W4)
else()
    target_compile_options(TitanAI PRIVATE -Wall -Wextra -Wpedantic)
endif()

target_compile_features(TitanAI PRIVATE cxx_std_20)
target_include_directories(TitanAI PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(TitanAI PRIVATE
    Qt6::Core
    Qt6::DBus
    Qt6::Sql
    Qt6::Network
    Qt6::Widgets
    Qt6::Multimedia
    Qt6::MultimediaWidgets
    Qt6::TextToSpeech
)

# Optional Vosk speech-to-text engine. When vosk_api.h and libvosk are found,
# real-time voice input is compiled in; otherwise the app still builds and the
# voice input feature is reported as unavailable at runtime.
find_path(VOSK_INCLUDE_DIR NAMES vosk_api.h)
find_library(VOSK_LIBRARY NAMES vosk)
if(VOSK_INCLUDE_DIR AND VOSK_LIBRARY)
    target_include_directories(TitanAI PRIVATE ${VOSK_INCLUDE_DIR})
    target_compile_definitions(TitanAI PRIVATE TITANAI_HAVE_VOSK=1)
    target_link_libraries(TitanAI PRIVATE ${VOSK_LIBRARY})
    message(STATUS "TitanAI: Vosk found - speech-to-text enabled")
else()
    message(WARNING "TitanAI: Vosk not found - speech-to-text disabled (install 'vosk-api' to enable)")
endif()

# Test runner executable
add_executable(titanai_tests
    tests/test_all.cpp
    ${TITANAI_MEMORY_SOURCES}
    ${TITANAI_GIT_ASSISTANT_SOURCES}
    ${TITANAI_PROJECT_ANALYZER_SOURCES}
    ${TITANAI_MONITORING_SOURCES}
    src/agent/agent.cpp
    src/llm/ollama_client.cpp
    src/llm/ollama_manager.cpp
    src/tools/code_fixer.cpp
    src/tools/disk_cleanup.cpp
    src/tools/file_organizer.cpp
    src/tools/package_manager.cpp
    src/tools/system_info.cpp
    src/tools/ui_developer.cpp
    src/tools/update_checker.cpp
    src/learning/task_tracker.cpp
    src/learning/activity_analyzer.cpp
    src/learning/suggestion_engine.cpp
    src/calendar/calendar_manager.cpp
    src/calendar/notification_manager.cpp
    src/power/power_manager.cpp
    src/agent/chat_history_manager.cpp
    src/tools/translation_assistant.cpp
    src/tools/web_search.cpp
    src/rag/embedding_client.cpp
    src/rag/text_extractor.cpp
    src/rag/text_chunker.cpp
    src/rag/rag_manager.cpp
    src/voice/audio_capture.cpp
    src/voice/speech_recognizer.cpp
    src/meeting/meeting_recorder.cpp
    src/terminal/terminal_types.cpp
    src/terminal/command_safety_validator.cpp
    src/terminal/terminal_executor.cpp
    src/terminal/terminal_assistant.cpp
    src/terminal/terminal_history_manager.cpp
    src/automation/automation_types.cpp
    src/automation/desktop_environment_detector.cpp
    src/automation/application_launcher.cpp
    src/automation/automation_policy.cpp
    src/automation/window_manager.cpp
    src/automation/automation_planner.cpp
    src/automation/automation_executor.cpp
    src/automation/automation_history_manager.cpp
)

target_compile_features(titanai_tests PRIVATE cxx_std_20)
target_include_directories(titanai_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(titanai_tests PRIVATE
    Qt6::Core
    Qt6::Sql
    Qt6::Network
    Qt6::Multimedia
    Qt6::Widgets
    Qt6::Test
)


# Monitoring fixtures require neither GPU hardware nor a running Ollama server.
add_executable(titanai_monitoring_tests
    tests/monitoring/test_monitoring.cpp
    src/gui/performance_page.cpp
    ${TITANAI_MONITORING_SOURCES}
    src/tools/system_info.cpp
    src/llm/ollama_client.cpp
)
target_include_directories(titanai_monitoring_tests PRIVATE src)
target_link_libraries(titanai_monitoring_tests PRIVATE Qt6::Core Qt6::Network Qt6::Test Qt6::Widgets)

enable_testing()
add_test(NAME titanai_tests COMMAND titanai_tests)
add_test(NAME titanai_monitoring_tests COMMAND titanai_monitoring_tests)

add_executable(titanai_project_analyzer_tests
    tests/project_analyzer/test_project_analyzer.cpp
    src/gui/project_analyzer_page.cpp
    ${TITANAI_PROJECT_ANALYZER_SOURCES}
    src/llm/ollama_client.cpp
    src/rag/embedding_client.cpp
    src/rag/rag_manager.cpp
    src/rag/text_chunker.cpp
    src/rag/text_extractor.cpp
)
target_include_directories(titanai_project_analyzer_tests PRIVATE src)
target_link_libraries(titanai_project_analyzer_tests PRIVATE Qt6::Core Qt6::Network Qt6::Widgets Qt6::Test)
target_compile_options(titanai_project_analyzer_tests PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME titanai_project_analyzer_tests COMMAND titanai_project_analyzer_tests)

add_executable(titanai_git_assistant_tests
    tests/git_assistant/test_git_assistant.cpp
    ${TITANAI_GIT_ASSISTANT_SOURCES}
    src/llm/ollama_client.cpp
)
target_include_directories(titanai_git_assistant_tests PRIVATE src)
target_link_libraries(titanai_git_assistant_tests PRIVATE Qt6::Core Qt6::Network Qt6::Test)
target_compile_options(titanai_git_assistant_tests PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME titanai_git_assistant_tests COMMAND titanai_git_assistant_tests)

add_executable(titanai_workflow_tests
    tests/workflow/test_workflow.cpp
    src/workflow/workflow_engine.cpp
    src/workflow/workflow_service.cpp
    src/automation/application_launcher.cpp
    src/terminal/command_safety_validator.cpp
    src/terminal/terminal_types.cpp
    src/terminal/terminal_executor.cpp
    src/tools/file_organizer.cpp
    ${TITANAI_GIT_ASSISTANT_SOURCES}
    ${TITANAI_PROJECT_ANALYZER_SOURCES}
    src/llm/ollama_client.cpp
    src/rag/embedding_client.cpp
    src/rag/rag_manager.cpp
    src/rag/text_chunker.cpp
    src/rag/text_extractor.cpp
)
target_include_directories(titanai_workflow_tests PRIVATE src)
target_link_libraries(titanai_workflow_tests PRIVATE Qt6::Core Qt6::Network Qt6::Test)
target_compile_options(titanai_workflow_tests PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME titanai_workflow_tests COMMAND titanai_workflow_tests)

add_executable(titanai_memory_tests
    tests/memory/test_memory.cpp
    ${TITANAI_MEMORY_SOURCES}
    src/rag/embedding_client.cpp
    src/llm/ollama_client.cpp
)
target_include_directories(titanai_memory_tests PRIVATE src)
target_link_libraries(titanai_memory_tests PRIVATE Qt6::Core Qt6::Network Qt6::Sql Qt6::Test)
target_compile_options(titanai_memory_tests PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME titanai_memory_tests COMMAND titanai_memory_tests)

add_executable(titanai_notification_tests
    tests/notifications/test_notifications.cpp
    ${TITANAI_NOTIFICATION_SOURCES}
    src/gui/notification_page.cpp
    src/llm/ollama_client.cpp
)
target_include_directories(titanai_notification_tests PRIVATE src)
target_link_libraries(titanai_notification_tests PRIVATE
    Qt6::Core Qt6::DBus Qt6::Network Qt6::Sql Qt6::Test Qt6::Widgets)
target_compile_options(titanai_notification_tests PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME titanai_notification_tests COMMAND titanai_notification_tests)
set_tests_properties(titanai_notification_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
