#include "gateway_mqtt_facade.h"

#include "config_service.h"
#include "gateway_mqtt.h"
#include "gateway_status_esp.h"

esp_err_t gateway_mqtt_facade_get_settings(gateway_mqtt_settings_t *out)
{
    return gateway_status_to_esp_err(config_service_get_mqtt_settings(out));
}

esp_err_t gateway_mqtt_facade_set_settings(const gateway_mqtt_settings_t *settings, bool keep_password)
{
    gateway_status_t status = config_service_set_mqtt_settings(settings, keep_password);
    if (status == GATEWAY_STATUS_OK) {
        gateway_mqtt_settings_changed();
    }
    return gateway_status_to_esp_err(status);
}

gateway_mqtt_state_t gateway_mqtt_facade_get_state(void)
{
    return gateway_mqtt_get_state();
}
