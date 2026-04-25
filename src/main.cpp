#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"

// Subsystem headers
#include "sensor/sensor.h"
#include "display/display.h"
#include "motor/motor.h"
#include "webserver/webserver.h"
#include "storage/storage.h"

int main() {
    stdio_init_all();

    if (cyw43_arch_init()) {
        return -1;
    }

    // TODO: Initialize sensor subsystem

    // TODO: Initialize display subsystem

    // TODO: Initialize motor subsystem

    // TODO: Initialize webserver subsystem

    // TODO: Initialize storage subsystem

    while (true) {
        // TODO: sensor - read pH test strip color

        // TODO: display - show pH reading on OLED

        // TODO: motor - advance/cut paper strip

        // TODO: webserver - serve latest reading

        // TODO: storage - log measurement

        sleep_ms(1000);
    }

    cyw43_arch_deinit();
    return 0;
}
