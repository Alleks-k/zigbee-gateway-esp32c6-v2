# ESP32-C6 Zigbee Gateway

Цей проєкт перетворює мікроконтролер **ESP32-C6** на Zigbee-шлюз (Coordinator) з веб-інтерфейсом для керування пристроями.

## Основні можливості

- **Zigbee Coordinator**: робота в ролі координатора Zigbee-мережі.
- **Веб-інтерфейс**: керування мережею та пристроями через браузер.
- **mDNS**: доступ за адресою `http://zigbee-gw2.local` (змінюється в `gateway_hostname_settings.h`).
- **Автозбереження**: список підключених пристроїв зберігається в NVS.
- **Керування пристроями**: On/Off команди для Zigbee-пристроїв.
- **RCP Auto-update**: підтримка оновлення прошивки радіо-копроцесора (за налаштуванням).
- **Вебсторінка всередині прошивки**: HTML, CSS і JS вбудовано в образ, окремого розділу для них немає.
- **Оновлення з браузера**: нова прошивка записується поруч зі старою; якщо вона не працює, шлюз сам повертається до попередньої.
- **AP fallback**: при невдалому STA-підключенні піднімається fallback AP для веб-налаштування.

## Апаратне забезпечення

- **Мікроконтролер**: ESP32-C6 (рекомендовано DevKit).
- **Flash**: 16 МБ. Таблиця розділів займає 9,2 МБ, тому плати з 4 або 8 МБ не підходять.
- **Живлення**: USB або зовнішнє 5V.

## Програмне забезпечення

- **Framework**: [ESP-IDF](https://github.com/espressif/esp-idf) `v5.5.x`.
- **Компоненти**: `esp-zboss-lib`, `esp-zigbee-lib`, `esp_rcp_update`, `mdns`.

## Налаштування та збірка

### 1. Клонування репозиторію

```bash
git clone https://github.com/Alleks-k/zigbee-gateway-esp32c6-v2.git
cd zigbee-gateway-esp32c6-v2
```

### 2. Конфігурація Wi-Fi та Zigbee

1. Скопіюйте файл-приклад у локальний override:

```bash
cp components/gateway_net/include/wifi_credentials.h.example components/gateway_net/include/wifi_credentials_local.h
```

2. Відкрийте `components/gateway_net/include/wifi_credentials_local.h` та впишіть SSID/пароль.
3. Опціонально, для локальних політик STA/AP:

```bash
cp components/gateway_net/include/wifi_settings.h.example components/gateway_net/include/wifi_settings_local.h
```

Також у розділі **ESP Zigbee gateway rcp update** можна налаштувати піни для RCP (для зовнішнього модуля) або залишити стандартні для вбудованого радіо.

Для зовнішнього модуля з автооновленням (`CONFIG_ZB_RADIO_SPINEL_UART=y`, `CONFIG_ZIGBEE_GW_AUTO_UPDATE_RCP=y`) спершу зберіть його прошивку в тому самому ESP-IDF, інакше збірка шлюзу зупиниться:

```bash
(cd "$IDF_PATH/examples/openthread/ot_rcp" && idf.py set-target esp32h2 build)
```

### 3. Збірка та прошивка

`idfw` бере ESP-IDF з `../esp-idf`, а якщо такої теки немає, то зі змінної `IDF_PATH`:

```bash
export IDF_PATH=/шлях/до/esp-idf
./idfw build
./idfw flash monitor
```

## CI parity локально

Щоб локально проганяти ті самі основні перевірки, що і в CI (`self-tests`), встановіть інструменти:

```bash
sudo apt-get update
sudo apt-get install -y build-essential cppcheck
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

## Фіксація фінального target rerun

Після фактичного прогона на платі збережіть лог:

```bash
./idfw -B build-selftest -p /dev/ttyACM0 flash monitor 2>&1 | tee selftest_run_$(date +%F_%H%M).log
```

Перевірте pass/fail маркери одним кроком:

```bash
./tools/check_target_selftest_log.sh selftest_run_YYYY-MM-DD_HHMM.log
```

Очікуваний результат:
- `Self-tests complete, failures=0`
- `SELF_TEST_APP: Self-tests passed`

## Використання

1. Після прошивки пристрій намагається підключитися до STA Wi-Fi.
2. При успіху відкрийте: **[http://zigbee-gw2.local](http://zigbee-gw2.local)**.
3. Якщо STA не підключився, шлюз створює власну мережу `ZigbeeGW-XXXX`. Підключіться до неї та відкрийте `http://192.168.4.1`.
4. Під час першого відкриття сторінки задайте пароль адміністратора. Без входу API та WebSocket недоступні.

### Паролі

- **Пароль точки доступу** випадковий для кожної плати. Він виводиться в USB-консоль, коли створюється і коли точка доступу запускається, а після входу його видно в налаштуваннях сторінки. Factory reset його не змінює. Власний пароль можна задати через `WIFI_AP_FALLBACK_PASSWORD` у `wifi_settings_local.h`. Якщо цей файл скопійовано зі старішого прикладу, приберіть із нього `your-strong-pass`: цей пароль загальновідомий.
- **Забутий пароль адміністратора:** на працюючому шлюзі утримуйте кнопку BOOT 10 секунд і відпустіть. Wi-Fi та пристрої збережуться. Factory reset теж скидає цей пароль.
- **Захист від підбору:** після 5 неправильних паролів пристрій чекає від 30 секунд до 5 хвилин. Для браузерів, які ще не входили, є також спільне обмеження: 20 неправильних паролів, далі один на 30 секунд. Поки хтось підбирає пароль, увійти з нового браузера зазвичай не вийде. Браузер, у якому вже входили з чинним паролем, це обмеження не зачіпає, якщо відкрити сторінку за тією самою адресою і не очищати cookie.
- Сторінка працює через HTTP без шифрування, тому не відкривайте шлюз в інтернет.

### Оновлення прошивки

1. Зберіть прошивку: `./idfw build`. Потрібен файл `build/esp_zigbee_gateway.bin`; вебсторінка вже всередині нього.
2. На сторінці шлюзу в картці **System** виберіть цей файл і натисніть «Оновити прошивку». Шлюз має бути підключений до Wi-Fi.
3. Шлюз перезапуститься, після чого увійдіть знову. Близько хвилини нова прошивка перевіряється: мають працювати Wi-Fi, Zigbee і сторінка. Не вимикайте шлюз у цей час.

Якщо нова прошивка падає, не запрацювала за 5 хвилин або шлюз вимкнули чи перезапустили під час перевірки, повертається попередня. Сторінка про це повідомить. Налаштування, пристрої та мережа Zigbee під час оновлення зберігаються.

**Перехід зі старішої версії.** Якщо на платі ще стара таблиця розділів (з розділами `factory` і `www`), один раз прошийте її через USB: `./idfw flash`. Не використовуйте `erase-flash`: він стирає налаштування. Далі можна оновлювати з браузера.

Прошивка не має підпису: шлюз перевіряє цілісність файлу і те, що це прошивка цього проєкту, але не її автора. Хто знає пароль адміністратора, може встановити будь-яку прошивку.

## API

- Поточна версія API: `/api/v1/*`.
- Legacy alias `/api/*` залишено для сумісності.
- `POST /api/v1/firmware` приймає файл прошивки як тіло запиту (`Content-Type: application/octet-stream`), `GET /api/v1/firmware` повертає версію і стан перевірки. Для цих маршрутів alias `/api/*` немає.
- `POST /api/v1/factory_reset` повертає `details` по групах reset: `wifi`, `devices`, `zigbee_storage`, `zigbee_fct`.

## Структура проєкту

- `components/gateway_app/` — bootstrap/orchestration і Zigbee runtime wiring.
- `components/gateway_core_facade/` — фасади для web/api: `gateway_device_zigbee_*`, `gateway_wifi_system_*`, `gateway_jobs_*`.
- `components/gateway_core/` — core business rules/use-cases (`config_service`, `device_service`).
- `components/gateway_core_persistence_adapter/` — boundary adapter між `gateway_core` і `gateway_core_storage` (map `gateway_status_t` <-> storage backend).
- `components/gateway_core_state/` — runtime state store (network/wifi/lqi cache).
- `components/gateway_core_storage/` — persistence layer (NVS KV/repositories/schema/partitions).
- `components/gateway_core_zigbee|gateway_core_wifi|gateway_core_system|gateway_core_jobs|gateway_core_events/` — доменні та platform adapters.
- `components/gateway_net/` — Wi-Fi STA/AP fallback та мережеві налаштування.
- `components/gateway_web/` — web facade (routes + composition API/WS/static).
- `components/gateway_web_api|gateway_web_ws|gateway_web_static/` — API handlers/use-cases, WebSocket, static serving.
- `main/main.c` — thin app entrypoint that delegates to bootstrap component.
- `main/web/www/` — фронтенд (index.html, style.css, script.js).
- `partitions.csv` — таблиця розділів.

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

## Архітектура

Детальний опис шарів і правил залежностей: [`ARCHITECTURE.md`](./ARCHITECTURE.md).

## Важливі зауваження

- Wi-Fi/Zigbee coexistence працює в 2.4 GHz на спільному радіоканалі.
- Поточне обмеження `MAX_DEVICES` за замовчуванням: 10 (див. `components/gateway_shared_config/include/gateway_config_types.h` і Kconfig).

---
**Author**: [Alleks-k](https://github.com/Alleks-k)
**License**: GNU Affero General Public License v3.0
