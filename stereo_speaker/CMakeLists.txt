cmake_minimum_required(VERSION 3.13)

add_executable(stereo_speaker
    src/main.c
    src/usb_descriptors.c
    src/usb_speaker.c
)

target_include_directories(stereo_speaker PRIVATE 
    ${CMAKE_CURRENT_LIST_DIR}/inc
    ${CMAKE_CURRENT_LIST_DIR}/../common/inc
    ${FREERTOS_KERNEL_PATH}/include/
    ${FREERTOS_KERNEL_PATH}/portable/ThirdParty/GCC/RP2040/include/
)

target_link_libraries(stereo_speaker PRIVATE 
    tinyusb_device tinyusb_board 
    pico_stdlib pico_i2S_audio pico_volume_ctrl pico_ssd1306 
    FreeRTOS-Kernel-Heap4
)

# create map/bin/hex/uf2 file in addition to ELF.
pico_add_extra_outputs(stereo_speaker)
