cmake_minimum_required(VERSION 3.25)

project(cpp_terminal
    VERSION 0.1.0
    DESCRIPTION "Terminale e Trading Engine C++20 su Bridge MT5 / Tickmill"
    LANGUAGES C CXX
)

# Opzioni di build configurabili dai preset
option(CPP_TERMINAL_BUILD_GUI "Compila interfaccia desktop Qt 6.8.3 (app_gui)" ON)
option(CPP_TERMINAL_BUILD_TESTS "Compila suite unit test Catch2 (CTest)" ON)
option(CPP_TERMINAL_ENABLE_ASAN "Abilita AddressSanitizer su Core, Headless e Tests" OFF)

# Directory di output unificate per eseguibili e librerie
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# Rimozione /RTC1 e abilitazione globale ASan prima di FetchContent (coerenza annotate_string/vector STL)
if(MSVC AND CPP_TERMINAL_ENABLE_ASAN)
    foreach(flag_var
        CMAKE_C_FLAGS_DEBUG
        CMAKE_CXX_FLAGS_DEBUG
        CMAKE_C_FLAGS_RELWITHDEBINFO
        CMAKE_CXX_FLAGS_RELWITHDEBINFO
    )
        if(${flag_var})
            string(REPLACE "/RTC1" "" ${flag_var} "${${flag_var}}")
            string(REPLACE "/RTCs" "" ${flag_var} "${${flag_var}}")
            string(REPLACE "/RTCu" "" ${flag_var} "${${flag_var}}")
        endif()
    endforeach()
    add_compile_options(/fsanitize=address)
endif()

# Funzione helper per applicare standard C++20 e warning rigorosi SOLO ai target interni
function(cpp_terminal_apply_warnings target_name)
    target_compile_features(${target_name} PUBLIC cxx_std_20)
    set_target_properties(${target_name} PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
    )

    if(MSVC)
        target_compile_options(${target_name} PRIVATE
            /W4
            /permissive-
            /utf-8
            /EHsc
            /fp:precise
            /Zc:__cplusplus
            /external:anglebrackets
            /external:W0
        )
    endif()

    target_compile_definitions(${target_name} PRIVATE
        ASIO_STANDALONE
        _WIN32_WINNT=0x0A00
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )
endfunction()

# ==============================================================================
# Dipendenze esterne via FetchContent (URL / SHA pinnati per riproducibilita')
# ==============================================================================
include(FetchContent)

# 1. Standalone Asio (tag asio-1-34-2)
FetchContent_Declare(
    asio
    URL https://github.com/chriskohlhoff/asio/archive/ed6aa8a13d51dfc6c00ae453fc9fb7df5d6ea963.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM
)
FetchContent_MakeAvailable(asio)

add_library(asio_standalone INTERFACE)
target_include_directories(asio_standalone SYSTEM INTERFACE "${asio_SOURCE_DIR}/asio/include")
target_compile_definitions(asio_standalone INTERFACE ASIO_STANDALONE _WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN)
if(WIN32)
    target_link_libraries(asio_standalone INTERFACE ws2_32 mswsock)
endif()

# 2. nlohmann/json (v3.12.0)
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
set(JSON_Install OFF CACHE BOOL "" FORCE)
set(JSON_SystemInclude ON CACHE BOOL "" FORCE)
FetchContent_Declare(
    nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM
)
FetchContent_MakeAvailable(nlohmann_json)

# 3. spdlog (v1.15.3)
set(SPDLOG_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_BENCH OFF CACHE BOOL "" FORCE)
set(SPDLOG_INSTALL OFF CACHE BOOL "" FORCE)
set(SPDLOG_SYSTEM_INCLUDES ON CACHE BOOL "" FORCE)
FetchContent_Declare(
    spdlog
    URL https://github.com/gabime/spdlog/archive/6fa36017cfd5731d617e1a934f0e5ea9c4445b13.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM
)
FetchContent_MakeAvailable(spdlog)
if(MSVC AND TARGET spdlog)
    target_compile_options(spdlog PRIVATE /utf-8)
endif()

# 4. SQLite3 amalgamation statica (3.54.1 - SHA3_256 verificato)
FetchContent_Declare(
    sqlite3
    URL https://www.sqlite.org/2026/sqlite-amalgamation-3540100.zip
    URL_HASH SHA3_256=92281c86e2957f9b9305890f9ac04204caa7b677cc868dc326d942689df28e30
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM
)
FetchContent_MakeAvailable(sqlite3)

add_library(sqlite3_static STATIC
    "${sqlite3_SOURCE_DIR}/sqlite3.c"
)
target_include_directories(sqlite3_static SYSTEM PUBLIC "${sqlite3_SOURCE_DIR}")
target_compile_definitions(sqlite3_static PUBLIC
    SQLITE_THREADSAFE=1
    SQLITE_ENABLE_FTS5=1
    SQLITE_DQS=0
)
if(MSVC)
    target_compile_options(sqlite3_static PRIVATE /W0 /utf-8)
endif()

# 5. Catch2 v3 (v3.8.1) solo se test abilitati
if(CPP_TERMINAL_BUILD_TESTS)
    set(CATCH_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
    set(CATCH_INSTALL_EXTRAS OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        Catch2
        URL https://github.com/catchorg/Catch2/archive/2b60af89e23d28eefc081bc930831ee9d45ea58b.zip
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SYSTEM
    )
    FetchContent_MakeAvailable(Catch2)
endif()

# ==============================================================================
# Libreria Core (100% C++20, rigorosamente Qt-free)
# ==============================================================================
add_library(cpp_terminal_core STATIC
    src/core/config.cpp
    src/core/clock_sync.cpp
    src/core/crash_handler.cpp
    src/core/logger.cpp
    src/core/secret_store.cpp
    src/core/snapshot_publisher.cpp
    src/protocol/binary_v2.cpp
    src/protocol/hmac_auth.cpp
    src/protocol/codec.cpp
    src/market/symbol_spec_cache.cpp
    src/market/bar_builder.cpp
    src/market/market_data_store.cpp
    src/risk/news_calendar.cpp
    src/risk/risk_manager.cpp
    src/analytics/performance_report.cpp
    src/analytics/optimizer.cpp
    src/execution/order_manager.cpp
    src/execution/reconciler.cpp
    src/execution/multi_account_replicator.cpp
    src/ops/alert_service.cpp
    src/ops/standby_lease.cpp
    src/ops/mt5_supervisor.cpp
    src/bridge/session_registry.cpp
    src/bridge/mt5_session.cpp
    src/bridge/tcp_server.cpp
    src/bridge/runtime_m2_wiring.cpp
    src/bridge/live_broker_adapter.cpp
    src/bridge/replay_adapter.cpp
    src/strategy/strategy_host.cpp
    src/strategy/strategy_factory.cpp
    src/strategy/params_loader.cpp
    src/strategy/strategies/ema_atr_breakout.cpp
    src/strategy/strategies/night_owl_mr.cpp
    src/strategy/strategies/micro_scalper.cpp
    src/storage/sqlite_db.cpp
    src/storage/intent_journal.cpp
    src/storage/persistence_writer.cpp
    src/storage/sqlite_smoke.cpp
    src/scheduler/capital_ledger.cpp
    src/scheduler/universe_selector.cpp
    src/scheduler/multi_agent_scheduler.cpp
    src/scheduler/promotion_evaluator.cpp
    src/ai/sentiment_service.cpp
    src/ai/ai_link_client.cpp
)
target_include_directories(cpp_terminal_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(cpp_terminal_core PUBLIC
    asio_standalone
    nlohmann_json::nlohmann_json
    spdlog::spdlog
    sqlite3_static
)
if(WIN32)
    target_link_libraries(cpp_terminal_core PUBLIC crypt32 winhttp bcrypt)
endif()
cpp_terminal_apply_warnings(cpp_terminal_core)

# ==============================================================================
# Eseguibile Headless / Daemon CLI (100% Qt-free)
# ==============================================================================
add_executable(app_headless
    src/app/main_headless.cpp
)
target_link_libraries(app_headless PRIVATE cpp_terminal_core)
cpp_terminal_apply_warnings(app_headless)

# ==============================================================================
# Motore di Ottimizzazione & Plateau Multi-Thread C++20 (app_optimizer)
# ==============================================================================
add_executable(app_optimizer
    src/app/main_optimizer.cpp
)
target_link_libraries(app_optimizer PRIVATE cpp_terminal_core)
cpp_terminal_apply_warnings(app_optimizer)

# ==============================================================================
# Eseguibile GUI Desktop Qt 6.8.3 Tema J.A.R.V.I.S. (100% C++20)
# ==============================================================================
if(CPP_TERMINAL_BUILD_GUI)
    find_package(Qt6 6.8 REQUIRED COMPONENTS
        Core
        Gui
        Widgets
        OpenGL
        OpenGLWidgets
        Svg
    )

    add_executable(app_gui
        src/app/main_gui.cpp
        src/ui/models/accounts_model.hpp
        src/ui/models/accounts_model.cpp
        src/ui/accounts_manager_dialog.hpp
        src/ui/accounts_manager_dialog.cpp
        src/ui/models/blotter_model.hpp
        src/ui/models/blotter_model.cpp
        src/ui/models/log_model.hpp
        src/ui/models/log_model.cpp
        src/ui/blotter_ticket_widget.hpp
        src/ui/blotter_ticket_widget.cpp
        src/ui/latency_histogram_widget.hpp
        src/ui/latency_histogram_widget.cpp
        src/ui/jarvis_backdrop_widget.hpp
        src/ui/jarvis_backdrop_widget.cpp
        src/ui/financial_chart_widget.hpp
        src/ui/financial_chart_widget.cpp
        src/ui/hud_frame.hpp
        src/ui/hud_frame.cpp
        src/ui/ops_hardening_widget.hpp
        src/ui/ops_hardening_widget.cpp
        src/ui/strategy_dock_widget.hpp
        src/ui/strategy_dock_widget.cpp
        src/ui/agent_timeline_widget.hpp
        src/ui/agent_timeline_widget.cpp
        src/ui/agent_timeline_dock.hpp
        src/ui/agent_timeline_dock.cpp
        src/ui/launch_bot_dialog.hpp
        src/ui/launch_bot_dialog.cpp
        src/ui/main_window.hpp
        src/ui/main_window.cpp
        resources/resources.qrc
    )

    set_target_properties(app_gui PROPERTIES
        AUTOMOC ON
        AUTORCC ON
        AUTOUIC OFF
        WIN32_EXECUTABLE OFF
    )

    target_link_libraries(app_gui PRIVATE
        cpp_terminal_core
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::OpenGL
        Qt6::OpenGLWidgets
        Qt6::Svg
    )
    cpp_terminal_apply_warnings(app_gui)

    # Deploy automatico delle DLL Qt 6 nella cartella bin post-compilazione
    get_target_property(QT_QMAKE_EXECUTABLE Qt6::qmake IMPORTED_LOCATION)
    if(QT_QMAKE_EXECUTABLE)
        get_filename_component(QT_BIN_DIR "${QT_QMAKE_EXECUTABLE}" DIRECTORY)
        find_program(WINDEPLOYQT_EXECUTABLE windeployqt HINTS "${QT_BIN_DIR}")
    endif()
    if(NOT WINDEPLOYQT_EXECUTABLE)
        find_program(WINDEPLOYQT_EXECUTABLE windeployqt HINTS "C:/Qt/6.8.3/msvc2022_64/bin")
    endif()

    if(WINDEPLOYQT_EXECUTABLE)
        add_custom_command(TARGET app_gui POST_BUILD
            COMMAND "${WINDEPLOYQT_EXECUTABLE}"
                --no-translations
                --no-system-d3d-compiler
                --no-compiler-runtime
                $<$<CONFIG:Debug>:--debug>
                $<$<NOT:$<CONFIG:Debug>>:--release>
                "$<TARGET_FILE:app_gui>"
            COMMENT "Deploy dipendenze Qt 6.8.3 per app_gui"
        )
    else()
        message(WARNING "windeployqt.exe non trovato: deploy manuale necessario per Qt6.")
    endif()
endif()

# ==============================================================================
# Suite Test Unitari (Catch2 v3 + CTest)
# ==============================================================================
if(CPP_TERMINAL_BUILD_TESTS)
    include(CTest)
    enable_testing()

    add_executable(cpp_terminal_tests
        tests/unit/test_m0_core.cpp
        tests/unit/test_m1_protocol_bridge.cpp
        tests/unit/test_m2_market_storage.cpp
        tests/unit/test_m3_execution_risk.cpp
        tests/unit/test_m4_ui_core.cpp
        tests/unit/test_m5_strategy_replay.cpp
        tests/unit/test_m6_hardening_ops.cpp
        tests/unit/test_m7_bot_launcher.cpp
        tests/unit/test_m8_optimizer.cpp
        tests/unit/test_s1_scheduler_storage.cpp
        tests/unit/test_s2_capital_universe.cpp
        tests/unit/test_s3_scheduler_fsm.cpp
        tests/unit/test_s4_promotion_demotion.cpp
        tests/unit/test_s5_bridge_20sym_100bot.cpp
        tests/unit/test_s6_sentiment_ailink.cpp
        tests/unit/test_s7_timeline_ui.cpp
    )
    target_link_libraries(cpp_terminal_tests PRIVATE
        cpp_terminal_core
        Catch2::Catch2WithMain
    )
    cpp_terminal_apply_warnings(cpp_terminal_tests)

    list(APPEND CMAKE_MODULE_PATH "${Catch2_SOURCE_DIR}/extras")
    include(Catch)
    catch_discover_tests(cpp_terminal_tests)
endif()
