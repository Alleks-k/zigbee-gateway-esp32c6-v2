# Розробка

Опис шарів і правил залежностей: [`ARCHITECTURE.md`](../ARCHITECTURE.md). Ручна перевірка на платі: [`SMOKE_TEST.md`](../SMOKE_TEST.md).

## Збірка з коду

Потрібен [ESP-IDF](https://github.com/espressif/esp-idf) 5.5.x. `idfw` бере його з `../esp-idf`, а якщо такої теки немає, то зі змінної `IDF_PATH`:

```bash
git clone https://github.com/Alleks-k/zigbee-gateway-esp32c6-v2.git
cd zigbee-gateway-esp32c6-v2
export IDF_PATH=/шлях/до/esp-idf
./idfw build
./idfw flash monitor
```

Файл для оновлення зі сторінки: `build/esp_zigbee_gateway.bin`. Вебсторінка вже всередині нього. Версію прошивки ESP-IDF бере з `git describe`.

### Локальні налаштування

Без них усе працює: мережу Wi-Fi вибирають на сторінці. Файли `*_local.h` не потрапляють у репозиторій, але їхній вміст потрапляє в прошивку, тому не поширюйте збірку з ними.

- Мережа Wi-Fi одразу в прошивці:

  ```bash
  cp components/gateway_net/include/wifi_credentials.h.example components/gateway_net/include/wifi_credentials_local.h
  ```

  Впишіть у новий файл назву мережі й пароль.

- Параметри Wi-Fi і власний пароль точки доступу (`WIFI_AP_FALLBACK_PASSWORD`):

  ```bash
  cp components/gateway_net/include/wifi_settings.h.example components/gateway_net/include/wifi_settings_local.h
  ```

  Щоб задати власний пароль, розкоментуйте рядок із `WIFI_AP_FALLBACK_PASSWORD` і впишіть у нього свій пароль. Якщо цей файл скопійовано зі старішого прикладу, приберіть із нього `your-strong-pass`: цей пароль загальновідомий.
- Адреса `zigbee-gw2.local`: `components/gateway_shared_config/include/gateway_hostname_settings.h`.
- Кількість пристроїв: `GATEWAY_MAX_DEVICES` у `./idfw menuconfig` (типово 10).

## Перевірки

Ті самі основні перевірки, що й у CI (`self-tests`), можна запустити локально. Встановіть інструменти:

```bash
sudo apt-get update
sudo apt-get install -y build-essential cppcheck ripgrep
```

Далі запустіть:

```bash
./tools/check_arch_rules.sh
./tools/check_component_edges.sh
./tools/run_host_tests.sh
./tools/run_static_analysis.sh
./tools/run_target_self_tests.sh
```

`run_target_self_tests.sh` потребує доступного `idf.py` (через `IDF_PY`, `IDF_PATH` або після source ESP-IDF environment).
Self-test build overlay конфігурації: `sdkconfig.selftest`.

### Self-tests на платі

Прошийте тестову прошивку й збережіть журнал:

```bash
./idfw -B build-selftest -p /dev/ttyACM0 flash monitor 2>&1 | tee selftest_run_$(date +%F_%H%M).log
```

Перевірте результат:

```bash
./tools/check_target_selftest_log.sh selftest_run_YYYY-MM-DD_HHMM.log
```

Очікуваний результат:
- `Self-tests complete, failures=0`
- `SELF_TEST_APP: Self-tests passed`

## API

Усі маршрути, крім входу, потребують сесії адміністратора. Стан також надходить через WebSocket `/ws`.

| Маршрут | Призначення |
|---|---|
| `GET /api/v1/status` | мережа Zigbee і список пристроїв |
| `GET /api/v1/health` | стан Zigbee, Wi-Fi, пам'яті, останні помилки |
| `GET /api/v1/lqi` | якість зв'язку з пристроями |
| `POST /api/v1/permit_join` | відкрити мережу для нових пристроїв |
| `POST /api/v1/control` | команда On/Off: `{"addr": 4097, "cmd": 1}`; поле `ep` необов'язкове. Яскравість: `{"addr": 4097, "level": 127}`, від 1 до 254; вмикає лампу |
| `POST /api/v1/rename`, `POST /api/v1/delete` | перейменувати або видалити пристрій |
| `GET /api/v1/wifi/scan`, `POST /api/v1/settings/wifi` | знайти мережі, зберегти мережу |
| `GET /api/v1/settings/ap` | пароль точки доступу |
| `GET /api/v1/settings/led`, `POST /api/v1/settings/led` | яскравість світлодіода: `{"brightness": "dim"}`; `off`, `dim` або `bright` |
| `GET /api/v1/settings/mqtt`, `POST /api/v1/settings/mqtt` | MQTT: `{"enabled": true, "host": "192.168.1.10", "port": 1883, "username": "gw", "password": "…"}`. У відповіді замість пароля `has_password`, а також `state`: `off`, `connecting`, `connected`, `unreachable`, `bad_login`, `refused`. Запит без `password` залишає збережений; якщо змінено адресу, порт або логін, відповідь `409 password_needed` |
| `POST /api/v1/reboot`, `POST /api/v1/factory_reset` | перезапуск, скидання; `details` скидання: `wifi`, `devices`, `zigbee_storage`, `zigbee_fct` |
| `POST /api/v1/jobs`, `GET /api/v1/jobs/<id>` | довгі операції у фоні |
| `GET /api/v1/firmware`, `POST /api/v1/firmware` | версія і стан перевірки; нова прошивка як тіло запиту (`application/octet-stream`) |
| `/api/v1/auth/*` | `status`, `setup`, `login`, `password`, `logout` |

Старі адреси `/api/*` без `v1` залишено для сумісності; для `firmware`, `settings/led`, `settings/mqtt` і `auth` їх немає.

## Структура проєкту

- `components/gateway_app/` — bootstrap/orchestration і Zigbee runtime wiring.
- `components/gateway_core_facade/` — фасади для web/api: `gateway_device_zigbee_*`, `gateway_wifi_system_*`, `gateway_jobs_*`.
- `components/gateway_core/` — core business rules/use-cases (`config_service`, `device_service`).
- `components/gateway_core_persistence_adapter/` — boundary adapter між `gateway_core` і `gateway_core_storage` (map `gateway_status_t` <-> storage backend).
- `components/gateway_core_state/` — runtime state store (network/wifi/lqi cache).
- `components/gateway_core_storage/` — persistence layer (NVS KV/repositories/schema/partitions).
- `components/gateway_core_zigbee|gateway_core_wifi|gateway_core_system|gateway_core_jobs|gateway_core_events/` — доменні та platform adapters.
- `components/gateway_mqtt/` — з'єднання з MQTT-брокером і лампи в Home Assistant (MQTT Discovery); теми описано в `gateway_mqtt_devices.h`.
- `components/gateway_net/` — підключення до Wi-Fi, точка доступу та мережеві налаштування.
- `components/gateway_web/` — web facade (routes + composition API/WS/static).
- `components/gateway_web_api|gateway_web_ws|gateway_web_static/` — API handlers/use-cases, WebSocket, static serving.
- `main/main.c` — thin app entrypoint that delegates to bootstrap component.
- `main/web/www/` — фронтенд (index.html, style.css, script.js).
- `partitions.csv` — таблиця розділів, 9,2 МБ із 16.

## Модель статусів у core

- У core-компонентах (`gateway_core`, `gateway_core_state`) використовується `gateway_status_t`.
- На межах з ESP-IDF (`gateway_app`, `gateway_net`, `gateway_core_facade`, `gateway_core_zigbee`) робиться явний мапінг `gateway_status_t <-> esp_err_t` через `gateway_status_esp.h`.
- `gateway_state` підтримує вибір lock backend через `gateway_state_set_lock_backend(...)`:
  - `GATEWAY_STATE_LOCK_BACKEND_FREERTOS` (default на ESP-IDF),
  - `GATEWAY_STATE_LOCK_BACKEND_NOOP` (лише коли увімкнено `CONFIG_GATEWAY_STATE_ALLOW_NOOP_LOCK_BACKEND`).
- Неявного fallback на `NOOP` немає: `NOOP` дозволено лише через явний opt-in (`gateway_state_set_lock_backend(GATEWAY_STATE_LOCK_BACKEND_NOOP)`) до першого `gateway_state_init/create`.
- У production тримайте `CONFIG_GATEWAY_STATE_ALLOW_NOOP_LOCK_BACKEND=n` (default); опція призначена для host/test-like профілів.

## Події пристроїв (boundary)

- `device_service` у core не публікує `esp_event` напряму.
- Core віддає події через notifier callbacks (`device_service_set_notifier`).
- `gateway_app` є boundary-adapter: приймає notifier callbacks і публікує `GATEWAY_EVENT_*` в ESP event loop.
