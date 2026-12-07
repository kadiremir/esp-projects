#include "bsp/esp-bsp.h"
#include "net.h"
#include "ui.h"
#include "weather.h"

void app_main(void)
{
    bsp_display_start();            /* RGB panel + GT1151 touch + LVGL task */
    bsp_display_backlight_on();

    net_init();                     /* NVS + Wi-Fi; rejoins the saved network */
    weather_init();                 /* needs NVS and net; the weather tile reads it */

    bsp_display_lock(0);
    launcher_create();
    bsp_display_unlock();
}
