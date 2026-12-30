# Zigbee Gateway Architecture

## Component Topology

### App Entry
- `main/`
- `main/main.c` is a thin entrypoint that delegates startup to `gateway_app`.

### App Orchestration
- `components/gateway_app`
- Startup/bootstrap flow and Zigbee runtime orchestration.
- Wires runtime context and binds adapters.

### Core Facades
- `components/gateway_core_facade`
- Boundary interfaces used by web/api:
  - `gateway_device_zigbee_*`
  - `gateway_wifi_system_*`
  - `gateway_jobs_*`
  - `gateway_mqtt_facade_*`
- Keeps transport-facing callers away from direct core subcomponent coupling.

### Core Domain + State + Persistence
- `components/gateway_core`
  - Core business rules/services (`config_service`, `device_service`).
  - Returns `gateway_status_t` in stateful core APIs.
- `components/gateway_core_persistence_adapter`
  - Adapter boundary between `gateway_core` and storage backend.
  - Owns translation between core status contract and storage calls.
- `components/gateway_core_state`
  - In-memory runtime state store (`network`, `wifi`, `lqi` cache).
- `components/gateway_core_storage`
  - Raw persistence and storage schema/partition ownership:
    - `storage_kv_nvs`
    - `config_repository_nvs`
    - `device_repository_nvs`
    - `storage_schema_nvs`
    - `storage_partitions_nvs`

### Core Subcomponents
- `components/gateway_core_zigbee`
  - Zigbee services, device operations, Zigbee-facing domain orchestration.
- `components/gateway_core_wifi`
  - Wi-Fi domain service contract (save/apply settings use-cases).
- `components/gateway_core_system`
  - Reboot/factory-reset/use-case level system operations.
- `components/gateway_core_events`
  - Domain event bus + event bridge.
- `components/gateway_core_jobs`
  - Async jobs queue/execution (`scan`, `lqi_refresh`, `reboot`, `factory_reset`).

### Network Adapter
- `components/gateway_net`
- Platform adapter layer for ESP-IDF networking runtime:
  - Wi-Fi station with background reconnects, access point for setup,
  - hostname/mDNS-related runtime support,
  - Wi-Fi scan/runtime telemetry adapter pieces.

### MQTT Adapter
- `components/gateway_mqtt`
- Owns the ESP-MQTT client: connects with the saved settings, reconnects, publishes `zigbee_gateway/<id>/status`
  (`online`, or `offline` as the last will). Settings are applied in its own task, because stopping a client can block.
- Shows the lamps in Home Assistant (MQTT Discovery). `GATEWAY_EVENT_DEVICE_LIST_CHANGED` wakes the same task, which sends
  what differs from what the broker has been told; after each connection it sends everything. `gateway_mqtt_devices` holds
  the messages and has no platform code. Commands go to `gateway_core_zigbee`.

### Web Facade
- `components/gateway_web`
- Thin facade over transport subcomponents.

### Web Subcomponents
- `components/gateway_web_api`
  - HTTP routes, handlers, request/response mapping, DTO contracts.
- `components/gateway_web_ws`
  - WebSocket session lifecycle and broadcasts (`devices_delta`, `health_state`, `lqi_update`).
- `components/gateway_web_static`
  - Static asset serving for `main/web/www/*`, embedded in the firmware image.

## Layering Rules

1. `gateway_web_api` depends on core only through `gateway_core_facade`.
2. `gateway_web_*` must not call Zigbee SDK directly.
3. `gateway_core_storage` is the single owner of app NVS keys/schema; `gateway_core` reaches it only via `gateway_core_persistence_adapter`.
4. Cross-cutting notifications should go through `gateway_core_events`.
5. `gateway_net` is adapter/platform runtime; business decisions stay in core services.
6. Core stateful APIs use `gateway_status_t`; mapping to `esp_err_t` happens at boundaries (facade/app/net/zigbee adapter).
7. `device_service` emits device notifications via notifier callbacks; `gateway_app` maps them to `esp_event_post`.
8. Public transport contract is `/api/v1/*` + WS typed envelopes.

## Runtime Flows (Canonical)

1. Control ON/OFF
- `POST /api/v1/control`
- `gateway_web_api -> api_usecases -> gateway_device_zigbee_facade -> gateway_core_zigbee`

2. Health/Status
- `GET /api/v1/status`, `GET /api/v1/health`
- `gateway_web_api -> api_usecases -> gateway_wifi_system_facade / gateway_device_zigbee_facade`

3. LQI
- `GET /api/v1/lqi`
- `POST /api/v1/jobs {type:lqi_refresh}`
- `gateway_web_api -> gateway_jobs_facade -> gateway_core_jobs -> gateway_core_zigbee`
- WS push: `type: lqi_update` from `gateway_web_ws`

4. Wi-Fi settings
- `POST /api/v1/settings/wifi`
- `gateway_web_api -> gateway_wifi_system_facade -> gateway_core_wifi/system -> gateway_net runtime apply`

## Factory Reset Contract

Factory reset is grouped and reported:
- `wifi` keys/settings,
- `devices` snapshot keys,
- Zigbee partitions (`zigbee_storage`, `zigbee_fct` when configured).

Response reports per-group status in JSON `details`.

## Radio Sharing Contract

- The ESP32-C6 has one radio. Espressif supports a Zigbee coordinator next to a Wi-Fi station, but not next to an access
  point, so each start serves either the access point or Zigbee (`wifi_ap_only()`). Changing the mode takes a restart.
- The access point is used when no Wi-Fi network is saved, and in setup mode. Setup mode is opened by the BOOT button or
  after a long time without the router; `gateway_setup_rules` holds the times. The request survives a restart in RTC
  memory, but not a power cut.
- Otherwise Zigbee starts after the first connection attempt (30 seconds at most), whatever its result, and the station
  keeps trying in the background.

## Firmware Update Contract

- Two slots (`ota_0`, `ota_1`) and `otadata`; the web page is part of the image.
- The first start after an update is a trial. `gateway_update_check` keeps the firmware after Wi-Fi, Zigbee and the web
  page have worked for 60 seconds without a break, and returns to the previous one if that has not happened within
  5 minutes. Zigbee counts as working when the network is restored or formed and the Zigbee task responds. If the check
  itself hangs, a hardware timer resets the gateway after 7 minutes. Any reset during the trial also returns to the previous firmware.
- The previous firmware must be able to read what the new one leaves in NVS. It refuses to start when the stored schema
  version is newer than its own, so ship support for a new schema one release before the migration to it.

## Current Technical Debt

1. `gateway_web_api` still has some large handler/builder files; continue mapper/use-case extraction.
2. `gateway_state` lock layer now supports selectable backends:
- `gateway_state_lock_freertos.c` (default for ESP-IDF targets),
- `gateway_state_lock_noop.c` (compiled only when `CONFIG_GATEWAY_STATE_ALLOW_NOOP_LOCK_BACKEND=y`),
- selection via `gateway_state_set_lock_backend(...)` before first `gateway_state_init/create`.
- no implicit fallback to `NOOP`; use explicit opt-in only for single-thread/host-like execution modes.
3. Integration coverage gaps:
- WS real socket lifecycle/backpressure,
- browser-level E2E contract for new health/LQI fields.

## Configuration & Secrets

Use tracked defaults with local overrides:
- `components/gateway_net/include/wifi_settings.h`
- optional local override headers (`*_local.h`, gitignored),
- example headers remain in repo for onboarding.
