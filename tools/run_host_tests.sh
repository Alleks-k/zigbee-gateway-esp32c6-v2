#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build-host"

mkdir -p "${BUILD_DIR}"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/components/gateway_core/include" \
    -I"${ROOT_DIR}/components/gateway_core_persistence_adapter/include" \
    -I"${ROOT_DIR}/components/gateway_core_storage/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    -I"${ROOT_DIR}/components/gateway_net/include" \
    "${ROOT_DIR}/tests/host/core_config_service_host_test.c" \
    "${ROOT_DIR}/components/gateway_core_persistence_adapter/src/gateway_persistence_adapter.c" \
    "${ROOT_DIR}/components/gateway_core/src/config_service.c" \
    -o "${BUILD_DIR}/core_config_service_host_test"

"${BUILD_DIR}/core_config_service_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/components/gateway_core/include" \
    -I"${ROOT_DIR}/components/gateway_core_storage/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/device_service_rules_host_test.c" \
    "${ROOT_DIR}/components/gateway_core/src/device_service_rules.c" \
    -o "${BUILD_DIR}/device_service_rules_host_test"

"${BUILD_DIR}/device_service_rules_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/components/gateway_core/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/device_service_persistence_host_test.c" \
    "${ROOT_DIR}/components/gateway_core/src/device_service.c" \
    "${ROOT_DIR}/components/gateway_core/src/device_service_persistence.c" \
    "${ROOT_DIR}/components/gateway_core/src/device_service_rules.c" \
    -o "${BUILD_DIR}/device_service_persistence_host_test"

"${BUILD_DIR}/device_service_persistence_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/components/gateway_core/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/device_service_lifecycle_failpaths_host_test.c" \
    "${ROOT_DIR}/components/gateway_core/src/device_service.c" \
    "${ROOT_DIR}/components/gateway_core/src/device_service_persistence.c" \
    "${ROOT_DIR}/components/gateway_core/src/device_service_rules.c" \
    -o "${BUILD_DIR}/device_service_lifecycle_failpaths_host_test"

"${BUILD_DIR}/device_service_lifecycle_failpaths_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/components/gateway_core/include" \
    -I"${ROOT_DIR}/components/gateway_core_persistence_adapter/include" \
    -I"${ROOT_DIR}/components/gateway_core_storage/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/factory_reset_policy_host_test.c" \
    "${ROOT_DIR}/components/gateway_core_persistence_adapter/src/gateway_persistence_adapter.c" \
    "${ROOT_DIR}/components/gateway_core/src/config_service.c" \
    -o "${BUILD_DIR}/factory_reset_policy_host_test"

"${BUILD_DIR}/factory_reset_policy_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/components/gateway_core/include" \
    -I"${ROOT_DIR}/components/gateway_web_api/include" \
    -I"${ROOT_DIR}/components/gateway_core_facade/include" \
    -I"${ROOT_DIR}/components/gateway_core_state/include" \
    -I"${ROOT_DIR}/components/gateway_core_wifi/include" \
    -I"${ROOT_DIR}/components/gateway_core_zigbee/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/api_usecases_host_test.c" \
    "${ROOT_DIR}/components/gateway_web_api/src/api_usecases.c" \
    "${ROOT_DIR}/components/gateway_web_api/src/api_usecases_zigbee.c" \
    "${ROOT_DIR}/components/gateway_web_api/src/api_usecases_system.c" \
    "${ROOT_DIR}/components/gateway_web_api/src/status_json_builder.c" \
    -o "${BUILD_DIR}/api_usecases_host_test"

"${BUILD_DIR}/api_usecases_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/components/gateway_web_api/include" \
    -I"${ROOT_DIR}/components/gateway_core_facade/include" \
    -I"${ROOT_DIR}/components/gateway_core_state/include" \
    -I"${ROOT_DIR}/components/gateway_core/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/api_usecases_ctx_host_test.c" \
    -o "${BUILD_DIR}/api_usecases_ctx_host_test"

"${BUILD_DIR}/api_usecases_ctx_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/components/gateway_core_zigbee/include" \
    -I"${ROOT_DIR}/components/gateway_core/include" \
    -I"${ROOT_DIR}/components/gateway_core_state/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/zigbee_service_ctx_host_test.c" \
    -o "${BUILD_DIR}/zigbee_service_ctx_host_test"

"${BUILD_DIR}/zigbee_service_ctx_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/components/gateway_web_ws/include" \
    -I"${ROOT_DIR}/components/gateway_web_api/include" \
    -I"${ROOT_DIR}/components/gateway_core_facade/include" \
    -I"${ROOT_DIR}/components/gateway_core_state/include" \
    -I"${ROOT_DIR}/components/gateway_core/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/ws_manager_ctx_contract_host_test.c" \
    -o "${BUILD_DIR}/ws_manager_ctx_contract_host_test"

"${BUILD_DIR}/ws_manager_ctx_contract_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/components/gateway_core_facade/include" \
    -I"${ROOT_DIR}/components/gateway_core_jobs/include" \
    -I"${ROOT_DIR}/components/gateway_core/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/gateway_jobs_facade_host_test.c" \
    "${ROOT_DIR}/components/gateway_core_facade/src/gateway_jobs_facade.c" \
    -o "${BUILD_DIR}/gateway_jobs_facade_host_test"

"${BUILD_DIR}/gateway_jobs_facade_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/components/gateway_core_facade/include" \
    -I"${ROOT_DIR}/components/gateway_core_jobs/include" \
    -I"${ROOT_DIR}/components/gateway_core/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/facade_typed_handles_contract_host_test.c" \
    -o "${BUILD_DIR}/facade_typed_handles_contract_host_test"

"${BUILD_DIR}/facade_typed_handles_contract_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/components/gateway_web/include" \
    -I"${ROOT_DIR}/components/gateway_web_ws/include" \
    -I"${ROOT_DIR}/components/gateway_web_api/include" \
    -I"${ROOT_DIR}/components/gateway_core_facade/include" \
    -I"${ROOT_DIR}/components/gateway_core_state/include" \
    -I"${ROOT_DIR}/components/gateway_core/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/ws_lifecycle_contract_host_test.c" \
    -o "${BUILD_DIR}/ws_lifecycle_contract_host_test"

"${BUILD_DIR}/ws_lifecycle_contract_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/components/gateway_app/include" \
    -I"${ROOT_DIR}/components/gateway_core/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/gateway_zigbee_runtime_ctx_host_test.c" \
    -o "${BUILD_DIR}/gateway_zigbee_runtime_ctx_host_test"

"${BUILD_DIR}/gateway_zigbee_runtime_ctx_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/components/gateway_web_auth/include" \
    "${ROOT_DIR}/tests/host/web_auth_host_test.c" \
    "${ROOT_DIR}/components/gateway_web_auth/src/web_auth.c" \
    -o "${BUILD_DIR}/web_auth_host_test"

"${BUILD_DIR}/web_auth_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/components/gateway_net/include" \
    "${ROOT_DIR}/tests/host/ap_password_host_test.c" \
    "${ROOT_DIR}/components/gateway_net/src/ap_password_format.c" \
    -o "${BUILD_DIR}/ap_password_host_test"

"${BUILD_DIR}/ap_password_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/tests/host/include_zigbee" \
    -I"${ROOT_DIR}/components/gateway_app/include" \
    -I"${ROOT_DIR}/components/gateway_app/src" \
    -I"${ROOT_DIR}/components/gateway_core/include" \
    -I"${ROOT_DIR}/components/gateway_core_state/include" \
    -I"${ROOT_DIR}/components/gateway_core_zigbee/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/on_off_poll_host_test.c" \
    "${ROOT_DIR}/components/gateway_app/src/gateway_zigbee_runtime_on_off.c" \
    "${ROOT_DIR}/components/gateway_core/src/device_service.c" \
    "${ROOT_DIR}/components/gateway_core/src/device_service_persistence.c" \
    "${ROOT_DIR}/components/gateway_core/src/device_service_rules.c" \
    -o "${BUILD_DIR}/on_off_poll_host_test"

"${BUILD_DIR}/on_off_poll_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/tests/host/include_idf" \
    -I"${ROOT_DIR}/components/gateway_core/include" \
    -I"${ROOT_DIR}/components/gateway_core_state/include" \
    -I"${ROOT_DIR}/components/gateway_core_zigbee/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/lqi_request_host_test.c" \
    "${ROOT_DIR}/components/gateway_core_zigbee/src/zigbee_service.c" \
    -Wl,--wrap=calloc -Wl,--wrap=free \
    -o "${BUILD_DIR}/lqi_request_host_test"

"${BUILD_DIR}/lqi_request_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/tests/host/include_idf" \
    -I"${ROOT_DIR}/components/gateway_core_storage/include" \
    "${ROOT_DIR}/tests/host/nvs_init_host_test.c" \
    "${ROOT_DIR}/components/gateway_core_storage/src/storage_partitions_nvs.c" \
    -o "${BUILD_DIR}/nvs_init_host_test"

"${BUILD_DIR}/nvs_init_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/components/gateway_app/src" \
    "${ROOT_DIR}/tests/host/update_rules_host_test.c" \
    "${ROOT_DIR}/components/gateway_app/src/gateway_update_rules.c" \
    -o "${BUILD_DIR}/update_rules_host_test"

"${BUILD_DIR}/update_rules_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/components/gateway_app/src" \
    "${ROOT_DIR}/tests/host/setup_rules_host_test.c" \
    "${ROOT_DIR}/components/gateway_app/src/gateway_setup_rules.c" \
    -o "${BUILD_DIR}/setup_rules_host_test"

"${BUILD_DIR}/setup_rules_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/components/gateway_app/src" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/led_rules_host_test.c" \
    "${ROOT_DIR}/components/gateway_app/src/gateway_led_rules.c" \
    -o "${BUILD_DIR}/led_rules_host_test"

"${BUILD_DIR}/led_rules_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/tests/host/include" \
    -I"${ROOT_DIR}/tests/host/include_ota" \
    -I"${ROOT_DIR}/components/gateway_core_system/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/firmware_update_host_test.c" \
    "${ROOT_DIR}/components/gateway_core_system/src/firmware_update.c" \
    -o "${BUILD_DIR}/firmware_update_host_test"

"${BUILD_DIR}/firmware_update_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/components/gateway_mqtt/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/mqtt_rules_host_test.c" \
    "${ROOT_DIR}/components/gateway_mqtt/src/gateway_mqtt_rules.c" \
    -o "${BUILD_DIR}/mqtt_rules_host_test"

"${BUILD_DIR}/mqtt_rules_host_test"

cc -std=c11 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}/components/gateway_mqtt/include" \
    -I"${ROOT_DIR}/components/gateway_shared_config/include" \
    "${ROOT_DIR}/tests/host/mqtt_devices_host_test.c" \
    "${ROOT_DIR}/components/gateway_mqtt/src/gateway_mqtt_devices.c" \
    -o "${BUILD_DIR}/mqtt_devices_host_test"

"${BUILD_DIR}/mqtt_devices_host_test"

echo "All host tests passed."
