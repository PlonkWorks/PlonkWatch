# phone_link: Gadgetbridge over Bluetooth LE (epic #7).
# gb_protocol.c and line_assembler.c are pure C and unit-tested on the PC
# (test/host); ble_nus.c and phone_link.c need the watch.
idf_component_register(
    SRCS
        "gb_protocol.c"
        "line_assembler.c"
        "ble_nus.c"
        "phone_link.c"
        "radio_session.c"
    INCLUDE_DIRS "include"
    REQUIRES
        bt
        watch_core
        timekeeping
        notifications
        board
        esp_timer
        esp_driver_usb_serial_jtag
)
