idf_component_register(
    SRCS "main.cpp" "listener.cpp" "speech.cpp" "face_ui.cpp" "sd_store.cpp" "reading.cpp" "knowledge.cpp" "library.cpp" "memory.cpp" "brain.cpp" "prefetch.cpp" "kana_text.cpp" "usb_console.cpp"
    INCLUDE_DIRS "."
    EMBED_FILES "talk_font.u8g2"
    REQUIRES chibi_asr chibi_llm kana_c koyori fvad m5unified nvs_flash esp_timer esp_psram esp_partition esp_rom esp_mm fatfs sdmmc esp_driver_sdmmc esp_driver_usb_serial_jtag)
target_compile_options(${COMPONENT_LIB} PRIVATE -Os)
