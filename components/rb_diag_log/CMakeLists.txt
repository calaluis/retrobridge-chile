# rb_diag_log — diag-web: the RAM log ring, its redaction, the esp_log capture body and the read-only HTTP
# API of the log panel. Pure C++17 (stdio only): no ESP-IDF, FreeRTOS or sockets. The firmware wires it in
# main/diag_web.cpp; the host tests build it as a plain static library.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/rb_build_flags.cmake)

set(rb_srcs
    "src/diag_api.cpp"
    "src/diag_page.cpp"
    "src/dir_listing.cpp"
    "src/line_capture.cpp"
    "src/lock_stats.cpp"
    "src/log_ring.cpp"
    "src/op_api.cpp"
    "src/op_registry.cpp"
    "src/panel_slot.cpp"
    "src/panel_state.cpp"
    "src/redactor.cpp")

if(ESP_PLATFORM)
    # Tarea SIO (E2, criterio +10 %): the capture path runs from IRAM, not from a cold flash cache.
    idf_component_register(SRCS ${rb_srcs} INCLUDE_DIRS "include" LDFRAGMENTS "linker.lf")
    rb_apply_build_flags(${COMPONENT_LIB})
else()
    add_library(rb_diag_log STATIC ${rb_srcs})
    target_include_directories(rb_diag_log PUBLIC include)
    rb_apply_build_flags(rb_diag_log)
endif()
