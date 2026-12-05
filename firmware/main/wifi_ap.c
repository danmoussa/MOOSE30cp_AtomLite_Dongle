#include "wifi_ap.h"

#include <string.h>

#include "esp_event.h"
#include "esp_mac.h"
#include "esp_private/wifi.h"
#include "esp_wifi.h"
#include "protocol.h"
#include "sdkconfig.h"
#include "serial_link.h"
#include "status_led.h"

static volatile bool s_ap_started;
static volatile int s_stations;

static void send_link_state(void)
{
    uint8_t msg[2] = {M30_CMD_LINK_STATE, (uint8_t)s_stations};
    serial_link_send(M30_FRAME_CTRL, msg, sizeof msg, true);
}

// Wi-Fi -> Car Thing: every frame the AP receives goes out on the serial link.
static esp_err_t on_wifi_rx(void *buffer, uint16_t len, void *eb)
{
    serial_link_send(M30_FRAME_NET, buffer, len, false);
    esp_wifi_internal_free_rx_buffer(eb);
    return ESP_OK;
}

// Car Thing -> Wi-Fi: frames from the serial link go out over the air unchanged.
// The Car Thing gives its virtual wlan0 this AP's MAC, so to the phone the frames
// come from the access point itself.
static void on_serial_net(const uint8_t *payload, size_t len)
{
    if (!s_ap_started || len < 14) {
        return;
    }
    esp_wifi_internal_tx(WIFI_IF_AP, (void *)payload, (uint16_t)len);
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;
    switch (id) {
    case WIFI_EVENT_AP_START:
        esp_wifi_internal_reg_rxcb(WIFI_IF_AP, on_wifi_rx);
        s_ap_started = true;
        status_set_ap_up(true);
        break;
    case WIFI_EVENT_AP_STOP:
        s_ap_started = false;
        esp_wifi_internal_reg_rxcb(WIFI_IF_AP, NULL);
        status_set_ap_up(false);
        break;
    case WIFI_EVENT_AP_STACONNECTED:
        s_stations++;
        status_set_stations(s_stations);
        send_link_state();
        break;
    case WIFI_EVENT_AP_STADISCONNECTED:
        if (s_stations > 0) {
            s_stations--;
        }
        status_set_stations(s_stations);
        send_link_state();
        break;
    default:
        break;
    }
}

void wifi_ap_get_mac(uint8_t mac[6])
{
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
}

int wifi_ap_station_count(void)
{
    return s_stations;
}

void wifi_ap_start(void)
{
    serial_link_set_handler(M30_FRAME_NET, on_serial_net);

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&init) != ESP_OK) {
        status_set_error(true);
        return;
    }
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));

    wifi_config_t cfg = {0};
    strlcpy((char *)cfg.ap.ssid, CONFIG_MOOSE30_SSID, sizeof cfg.ap.ssid);
    cfg.ap.ssid_len = (uint8_t)strlen(CONFIG_MOOSE30_SSID);
    strlcpy((char *)cfg.ap.password, CONFIG_MOOSE30_PASSPHRASE, sizeof cfg.ap.password);
    cfg.ap.channel = CONFIG_MOOSE30_CHANNEL;
    cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    cfg.ap.max_connection = 4;
    cfg.ap.beacon_interval = 100;
    cfg.ap.pmf_cfg.required = false;
    // A bad SSID or passphrase from menuconfig (passphrase must be 8-63 chars)
    // shows red on the LED instead of crash-looping with no console to explain it.
    if (esp_wifi_set_config(WIFI_IF_AP, &cfg) != ESP_OK) {
        status_set_error(true);
        return;
    }
    // 20 MHz keeps 2.4 GHz robust in a car; not fatal if the driver refuses it here.
    (void)esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);

    if (esp_wifi_start() != ESP_OK) {
        status_set_error(true);
    }
}
