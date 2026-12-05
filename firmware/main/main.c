// MOOSE30 adapter firmware for the M5Stack Atom Lite.
// Powers the Car Thing, runs the Wi-Fi hotspot as a raw frame bridge over the
// USB-C serial link, and plays music out a PCM5102A to the car's aux input.
#include "audio_out.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "moose_id.h"
#include "nvs_flash.h"
#include "serial_link.h"
#include "status_led.h"
#include "wifi_ap.h"

void app_main(void)
{
    status_led_start();

    // Wi-Fi keeps PHY calibration in NVS
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    // The link starts first so the heartbeat task and the Wi-Fi receive callback
    // always have queues to send into. A frame that arrives in the few ms before
    // its handler registers is ignored; the Car Thing repeats HELLO until answered.
    serial_link_start();
    moose_id_start();
    audio_out_start();
    wifi_ap_start();
}
