idf_component_register(SRCS "src/koyori.cpp" "src/KoyoriVoice.cpp" "src/frontend/reading.cpp"
    INCLUDE_DIRS "src" REQUIRES esp_timer espressif__esp-dsp)
target_compile_definitions(${COMPONENT_LIB} PRIVATE KOYORI_ESP_DSP=1)
target_compile_options(${COMPONENT_LIB} PRIVATE -O3 -fno-math-errno -fno-trapping-math -Wno-unused-variable -Wno-unused-function)
