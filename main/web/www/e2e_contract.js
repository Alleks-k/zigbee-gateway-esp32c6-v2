(function () {
    const resultsEl = document.getElementById('results');

    function addResult(ok, text) {
        const li = document.createElement('li');
        li.className = ok ? 'pass' : 'fail';
        li.textContent = `${ok ? 'PASS' : 'FAIL'}: ${text}`;
        resultsEl.appendChild(li);
        if (!ok) {
            throw new Error(text);
        }
    }

    function sleep(ms) {
        return new Promise((resolve) => setTimeout(resolve, ms));
    }

    function waitFor(predicate, timeoutMs, label) {
        return new Promise((resolve, reject) => {
            const start = Date.now();
            const tick = () => {
                if (predicate()) {
                    resolve();
                    return;
                }
                if (Date.now() - start > timeoutMs) {
                    reject(new Error(`timeout: ${label}`));
                    return;
                }
                setTimeout(tick, 20);
            };
            tick();
        });
    }

    class MockWebSocket {
        static instances = [];
        constructor(url) {
            this.url = url;
            this.readyState = 0;
            MockWebSocket.instances.push(this);
            setTimeout(() => {
                this.readyState = 1;
                if (typeof this.onopen === 'function') {
                    this.onopen();
                }
            }, 10);
        }
        send() {}
        close() {
            this.readyState = 3;
            if (typeof this.onclose === 'function') {
                this.onclose({ code: 1000, reason: 'closed', wasClean: true });
            }
        }
        emitJson(obj) {
            if (typeof this.onmessage === 'function') {
                this.onmessage({ data: JSON.stringify(obj) });
            }
        }
    }

    const jobs = new Map();
    const submittedJobTypes = [];
    let nextJobId = 1;
    const statusPayload = {
        status: 'ok',
        data: {
            pan_id: 0x1234,
            channel: 15,
            short_addr: 0,
            devices: [{ short_addr: 0x1001, name: 'Lamp A' }],
        },
    };
    const healthPayload = {
        status: 'ok',
        data: {
            zigbee: { started: true, pan_id: 0x1234, channel: 15, short_addr: 0 },
            wifi: { sta_connected: true, fallback_ap_active: false, network_saved: true, active_ssid: 'TestNet', rssi: -52, link_quality: 'good', ip: '192.168.1.11' },
            nvs: { schema_version: 1 },
            system: { uptime_ms: 10000, heap_free: 200000, heap_min: 180000, heap_largest_block: 128000, temperature_c: 45.0 },
            errors: [],
        },
    };
    const lqiPayload = { status: 'ok', data: { neighbors: [], source: 'unknown', updated_ms: 1 } };

    const led = { brightness: 'dim', refuse: false };
    const mqtt = { enabled: false, host: '', port: 1883, username: '', has_password: false, state: 'off' };
    const mqttSaves = [];
    let mqttRefuse = '';
    const firmware = { version: 'v1 (0abcdef0)', on_trial: false, returned: false, returned_from_version: '' };
    const auth = { configured: false, authenticated: false, password: '', rejectNext: false };
    function authRoute(action, options, jsonResponse) {
        const body = options.body ? JSON.parse(options.body) : {};
        const fail = (status, code, message) => jsonResponse({ status: 'error', error: { code, message } }, status);
        const signIn = () => {
            auth.authenticated = true;
            return jsonResponse({ status: 'ok', data: { message: 'Signed in' } });
        };
        switch (action) {
        case 'status':
            return jsonResponse({ status: 'ok', data: { configured: auth.configured, authenticated: auth.authenticated } });
        case 'setup':
            auth.configured = true;
            auth.password = body.password;
            return signIn();
        case 'login':
            if (body.password === 'locked-out') return fail(429, 'too_many_attempts', 'Too many attempts, retry in 42 s');
            return body.password === auth.password ? signIn() : fail(403, 'wrong_password', 'Wrong password');
        case 'password':
            if (body.old_password !== auth.password) return fail(403, 'wrong_password', 'Wrong password');
            auth.password = body.password;
            return signIn();
        default:
            auth.authenticated = false;
            return jsonResponse({ status: 'ok', data: {} });
        }
    }

    const originalFetch = window.fetch.bind(window);
    const freshNotice = document.getElementById('setupNotice').cloneNode(true);
    window.WebSocket = MockWebSocket;
    window.fetch = async (url, options = {}) => {
        const method = (options.method || 'GET').toUpperCase();
        const path = String(url);

        function jsonResponse(payload, status) {
            return new Response(JSON.stringify(payload), {
                status: status || 200,
                headers: { 'Content-Type': 'application/json' },
            });
        }

        if (path.includes('/api/v1/auth/')) {
            return authRoute(path.split('/auth/')[1], options, jsonResponse);
        }
        if (!auth.authenticated || auth.rejectNext) {
            auth.rejectNext = false;
            return jsonResponse({ status: 'error', error: { code: 'unauthorized', message: 'Sign in required' } }, 401);
        }
        if (path.endsWith('/api/v1/firmware') && method === 'GET') {
            return jsonResponse({ status: 'ok', data: { ...firmware } });
        }
        if (path.endsWith('/api/v1/settings/led')) {
            if (method === 'POST') {
                if (led.refuse) return jsonResponse({ status: 'error', error: { code: 'x', message: 'x' } }, 500);
                led.brightness = JSON.parse(options.body).brightness;
            }
            return jsonResponse({ status: 'ok', data: { brightness: led.brightness } });
        }
        if (path.endsWith('/api/v1/settings/mqtt')) {
            if (method === 'GET') return jsonResponse({ status: 'ok', data: { ...mqtt } });
            const body = JSON.parse(options.body);
            mqttSaves.push(body);
            if (mqttRefuse) return jsonResponse({ status: 'error', error: { code: mqttRefuse, message: 'x' } }, 409);
            const { password, ...rest } = body;
            Object.assign(mqtt, rest, { state: 'connecting' }); // the gateway closes the old connection first
            if (password) mqtt.has_password = true;
            return jsonResponse({ status: 'ok', data: { message: 'Saved' } });
        }
        if (path.endsWith('/api/v1/settings/ap') && method === 'GET') {
            return jsonResponse({ status: 'ok', data: { password: 'abcd-<b>-6789' } });
        }
        if (path.endsWith('/api/v1/status') && method === 'GET') {
            return jsonResponse(statusPayload);
        }
        if (path.endsWith('/api/v1/health') && method === 'GET') {
            return jsonResponse(healthPayload);
        }
        if (path.endsWith('/api/v1/lqi') && method === 'GET') {
            return jsonResponse(lqiPayload);
        }
        if (path.endsWith('/api/v1/jobs') && method === 'POST') {
            const body = options.body ? JSON.parse(options.body) : {};
            submittedJobTypes.push(String(body.type || ''));
            const id = nextJobId++;
            const result = body.type === 'scan'
                ? { networks: [{ ssid: 'TestNet-A', rssi: -40, auth: 3 }, { ssid: 'TestNet-B', rssi: -70, auth: 0 }] }
                : { message: 'ok' };
            jobs.set(id, { state: 'succeeded', done: true, result });
            return jsonResponse({ status: 'ok', data: { job_id: id } });
        }
        const jobMatch = path.match(/\/api\/v1\/jobs\/(\d+)$/);
        if (jobMatch && method === 'GET') {
            const id = Number(jobMatch[1]);
            const job = jobs.get(id) || { state: 'failed', done: true, result: { error: 'not found' } };
            return jsonResponse({ status: 'ok', data: job });
        }
        return jsonResponse({ status: 'error', error: { message: `unhandled mock route: ${method} ${path}` } }, 404);
    };

    async function runContracts() {
        resultsEl.innerHTML = '';
        addResult(true, 'Harness started');

        const byId = (id) => document.getElementById(id);
        const overlayShown = () => byId('authOverlay').style.display === 'block';
        const submitAuthForm = (password, repeat) => {
            byId('authPassword').value = password;
            byId('authRepeat').value = repeat || '';
            byId('authForm').requestSubmit();
        };
        await waitFor(overlayShown, 2000, 'setup screen');
        addResult(byId('authRepeatRow').style.display === 'block' && MockWebSocket.instances.length === 0,
            'first visit asks to set a password and loads nothing else');
        submitAuthForm('short', 'short');
        addResult(byId('authError').textContent.includes('щонайменше 8'), 'short password is refused');
        submitAuthForm('first password', 'other password');
        addResult(byId('authError').textContent.includes('не збігаються') && !auth.configured, 'mismatched passwords are refused');
        submitAuthForm('first password', 'first password');
        await waitFor(() => !overlayShown(), 2000, 'setup done');
        addResult(auth.password === 'first password', 'setup signs in');

        await waitFor(() => MockWebSocket.instances.length > 0, 1000, 'websocket init');
        await waitFor(() => {
            const ws = document.getElementById('ws-status');
            return ws && ws.textContent.includes('Online');
        }, 2000, 'ws online');
        addResult(true, 'WS connected and online badge updated');

        await waitFor(() => document.getElementById('panId').textContent.includes('0x1234'), 2000, 'status pan_id');
        addResult(true, 'status contract rendered to DOM');

        await waitFor(() => document.getElementById('wifiState').textContent.includes('STA Connected'), 2000, 'health wifi');
        addResult(true, 'health contract rendered to DOM');

        auth.authenticated = false; // the gateway rebooted
        window.fetchStatus();
        await waitFor(overlayShown, 2000, 'login screen');
        addResult(byId('authRepeatRow').style.display === 'none', 'expired session asks to sign in');
        submitAuthForm('wrong password');
        await waitFor(() => byId('authError').textContent === 'Неправильний пароль.', 2000, 'wrong password text');
        submitAuthForm('locked-out');
        await waitFor(() => byId('authError').textContent.includes('через 42 с'), 2000, 'lock text');
        addResult(overlayShown(), 'wrong password and lock are explained');
        submitAuthForm('first password');
        await waitFor(() => !overlayShown(), 2000, 'login');
        addResult(MockWebSocket.instances.length === 1, 'signing in again does not duplicate the WebSocket');

        byId('oldPassword').value = 'first password';
        byId('newPassword').value = byId('newPasswordRepeat').value = 'second password';
        byId('passwordForm').requestSubmit();
        await waitFor(() => auth.password === 'second password', 2000, 'password change');
        await waitFor(() => byId('newPassword').value === '', 2000, 'password fields cleared');
        addResult(!overlayShown(), 'password change keeps this page signed in');

        auth.rejectNext = true; // a poll that was sent with the old cookie
        await window.fetchStatus();
        await new Promise((resolve) => setTimeout(resolve, 200));
        addResult(!auth.rejectNext && !overlayShown(), 'a late 401 does not hide a signed-in page');

        addResult(byId('apPassword').textContent === '', 'access point password is hidden at first');
        byId('showApPasswordBtn').click();
        await waitFor(() => byId('apPassword').textContent === 'abcd-<b>-6789', 2000, 'access point password');
        addResult(true, 'access point password is shown on request');

        const ledSelect = byId('ledBrightness');
        const chooseLed = (value) => {
            ledSelect.value = value;
            ledSelect.dispatchEvent(new Event('change'));
        };
        addResult(!ledSelect.disabled && ledSelect.value === 'dim', 'saved LED brightness is shown');
        chooseLed('off');
        await waitFor(() => !ledSelect.disabled, 2000, 'LED brightness saved');
        addResult(led.brightness === 'off' && ledSelect.value === 'off', 'LED brightness is sent to the gateway');
        led.refuse = true;
        chooseLed('bright');
        await waitFor(() => !ledSelect.disabled, 2000, 'LED brightness refused');
        addResult(led.brightness === 'off' && ledSelect.value === 'off', 'a refused LED brightness is not shown as set');

        const mqttText = () => byId('mqttState').textContent;
        const typeMqtt = (id, value) => {
            byId(id).value = value;
            byId(id).dispatchEvent(new Event('input', { bubbles: true }));
        };
        const submitMqtt = async () => {
            const count = mqttSaves.length;
            byId('mqttForm').requestSubmit();
            await waitFor(() => mqttSaves.length > count && !byId('mqttSaveBtn').disabled, 2000, 'MQTT saved');
            return mqttSaves[mqttSaves.length - 1];
        };
        addResult(mqttText() === 'Вимкнено.' && byId('mqttPort').value === '1883' && !byId('mqttSaveBtn').disabled,
            'MQTT is turned off at first');
        byId('mqttEnabled').checked = true;
        byId('mqttForm').requestSubmit();
        addResult(mqttSaves.length === 0, 'MQTT needs the address of the broker');
        typeMqtt('mqttHost', ' 192.168.1.10 ');
        typeMqtt('mqttUser', 'gateway');
        typeMqtt('mqttPassword', 'secret "1"');
        await window.fetchMqtt();
        addResult(byId('mqttHost').value === ' 192.168.1.10 ' && byId('mqttPassword').value === 'secret "1"',
            'a refresh does not overwrite MQTT settings that are being edited');
        let sentMqtt = await submitMqtt();
        addResult(sentMqtt.enabled === true && sentMqtt.host === '192.168.1.10' && sentMqtt.port === 1883 &&
            sentMqtt.username === 'gateway' && sentMqtt.password === 'secret "1"', 'MQTT settings are sent to the gateway');
        addResult(mqttText().startsWith('Підключення') && byId('mqttPassword').value === '' &&
            byId('mqttPassword').placeholder.startsWith('Збережено'), 'the saved MQTT password is not shown');
        mqtt.state = 'connected';
        await waitFor(() => mqttText() === 'Підключено до брокера.', 4000, 'MQTT connected');
        addResult(true, 'the MQTT connection appears without a reload');
        mqtt.state = 'bad_login';
        await window.fetchMqtt();
        addResult(mqttText().includes('логін або пароль'), 'a refused MQTT password is explained');
        sentMqtt = await submitMqtt();
        addResult(!('password' in sentMqtt), 'an empty field keeps the saved MQTT password');
        typeMqtt('mqttPassword', 'ї'.repeat(65));
        const savesBefore = mqttSaves.length;
        byId('mqttForm').requestSubmit();
        addResult(mqttSaves.length === savesBefore && byId('toast').textContent.includes('задовгий'),
            'a too long MQTT password is refused before it is sent');
        byId('mqttPassword').value = '';
        mqttRefuse = 'password_needed';
        typeMqtt('mqttHost', '192.168.1.11');
        await submitMqtt();
        addResult(byId('toast').textContent.includes('введіть пароль ще раз') && byId('mqttHost').value === '192.168.1.11',
            'another broker needs the MQTT password again');
        mqttRefuse = '';
        typeMqtt('mqttPassword', 'other');
        await submitMqtt();
        mqtt.state = 'off';
        await window.fetchMqtt();
        addResult(mqttText().includes('після запуску Zigbee'), 'MQTT that has not started yet is explained');

        byId('mqttEnabled').checked = false;
        await submitMqtt();
        addResult(mqttText() === 'Вимкнено.', 'turning MQTT off is shown at once');

        const firmwareState = () => byId('firmwareState').textContent;
        addResult(byId('firmwareVersion').textContent === 'Версія: v1 (0abcdef0)', 'running firmware version is shown');
        const uploads = [];
        class MockUpload {
            constructor() { this.upload = {}; this.headers = {}; }
            open(method, url) { this.target = `${method} ${url}`; }
            setRequestHeader(name, value) { this.headers[name] = value; }
            send(body) { this.body = body; uploads.push(this); }
            finish(status, code) {
                this.status = status;
                this.responseText = status === 200 ? '{"status":"ok"}' : JSON.stringify({ status: 'error', error: { code } });
                this.onload();
            }
        }
        const originalXhr = window.XMLHttpRequest;
        const originalConfirm = window.confirm;
        let reloads = 0;
        let confirmed = false;
        window.XMLHttpRequest = MockUpload;
        window.confirm = () => confirmed;
        window.reloadPage = () => { reloads++; };

        byId('firmwareBtn').click();
        await sleep(20);
        addResult(uploads.length === 0 && byId('toast').textContent.includes('виберіть файл'), 'update without a file asks for one');
        const huge = new DataTransfer();
        huge.items.add(new File([new Uint8Array(4 * 1024 * 1024 + 1)], 'huge.bin'));
        byId('firmwareFile').files = huge.files;
        window.confirm = () => true;
        byId('firmwareBtn').click();
        await sleep(20);
        window.confirm = () => confirmed;
        addResult(uploads.length === 0 && firmwareState().includes('завеликий'), 'an oversized file is not sent');
        const files = new DataTransfer();
        files.items.add(new File(['firmware'], 'esp_zigbee_gateway.bin'));
        byId('firmwareFile').files = files.files;
        byId('firmwareBtn').click();
        await sleep(20);
        addResult(uploads.length === 0, 'update starts only after confirmation');

        confirmed = true;
        byId('firmwareBtn').click();
        await waitFor(() => uploads.length === 1, 1000, 'firmware upload');
        addResult(uploads[0].target === 'POST /api/v1/firmware' && uploads[0].body.name === 'esp_zigbee_gateway.bin' &&
            uploads[0].headers['Content-Type'] === 'application/octet-stream', 'firmware is sent as the raw body');
        uploads[0].upload.onprogress({ lengthComputable: true, loaded: 1, total: 4 });
        addResult(byId('firmwareProgress').value === 25 && byId('firmwareBtn').disabled, 'upload progress is shown');
        uploads[0].finish(400, 'firmware_wrong_image');
        await waitFor(() => firmwareState().includes('не прошивка цього шлюзу'), 1000, 'wrong image text');
        addResult(!byId('firmwareBtn').disabled && byId('firmwareProgress').style.display === 'none' && reloads === 0,
            'a refused file is explained and can be replaced');

        byId('firmwareBtn').click();
        await waitFor(() => uploads.length === 2, 1000, 'second upload');
        uploads[1].onerror();
        await waitFor(() => firmwareState().includes('перервався'), 1000, 'lost connection text');
        addResult(!byId('firmwareBtn').disabled, 'a lost upload can be repeated');

        byId('firmwareBtn').click();
        await waitFor(() => uploads.length === 3, 1000, 'third upload');
        uploads[2].finish(200);
        await waitFor(() => firmwareState().includes('перезапускається'), 1000, 'restart text');
        await sleep(2300);
        addResult(reloads === 0, 'the page waits while the old firmware still answers');
        const beforeOutage = window.fetch;
        let outagePolls = 0;
        window.fetch = async () => { outagePolls++; throw new TypeError('Failed to fetch'); };
        await waitFor(() => outagePolls > 0, 4000, 'poll during the outage');
        await sleep(50);
        addResult(reloads === 0, 'the page waits while the gateway is down');
        window.fetch = beforeOutage;
        await waitFor(() => reloads === 1, 4000, 'reload after restart');
        addResult(true, 'the page reloads after the gateway restarts');
        byId('firmwareBtn').click();
        await waitFor(() => uploads.length === 4, 1000, 'fourth upload');
        uploads[3].finish(200);
        firmware.on_trial = true; // restarted, and another tab has already signed in
        await waitFor(() => reloads === 2, 4000, 'reload with a session from another tab');
        addResult(true, 'signing in from another tab does not leave the page waiting');

        await window.fetchFirmwareInfo();
        addResult(firmwareState().includes('перевіряється') && byId('firmwareBtn').disabled, 'a firmware on trial is announced');
        firmware.on_trial = false;
        await waitFor(() => firmwareState().includes('нова прошивка працює'), 7000, 'confirmation without any action');
        addResult(!byId('firmwareBtn').disabled, 'a confirmed firmware is announced');

        firmware.on_trial = true;
        await window.fetchFirmwareInfo();
        auth.rejectNext = true;
        await window.fetchFirmwareInfo();
        addResult(reloads === 2, 'a 401 during the trial does not reload a page where a password may be typed');
        firmware.on_trial = false;
        firmware.returned = true;
        firmware.returned_from_version = '<b>v2</b>';
        await window.fetchFirmwareInfo();
        addResult(firmwareState().includes('Прошивка <b>v2</b> не запрацювала'), 'a failed update is announced right after the trial');
        firmware.returned = false;

        const firmwareVersionBefore = firmware.version;
        firmware.version = 'v2 (11111111)';
        MockWebSocket.instances[0].onopen(); // reconnected after a restart
        await waitFor(() => reloads === 3, 1000, 'reload after a version change');
        addResult(true, 'an open page reloads when the gateway runs another firmware');
        firmware.version = firmwareVersionBefore;

        const beforeFailure = window.fetch;
        let infoCalls = 0;
        window.fetch = async (url, options) => {
            if (String(url).endsWith('/firmware') && ++infoCalls === 1) throw new TypeError('Failed to fetch');
            return beforeFailure(url, options);
        };
        await window.fetchFirmwareInfo();
        await waitFor(() => infoCalls === 2, 7000, 'second info request');
        window.fetch = beforeFailure;
        addResult(true, 'a failed firmware request is repeated');

        const changed = new File(['x'], 'esp_zigbee_gateway.bin');
        changed.slice = () => ({ arrayBuffer: () => Promise.reject(new DOMException('changed', 'NotReadableError')) });
        await window.updateFirmware(changed);
        await window.fetchFirmwareInfo();
        addResult(uploads.length === 4 && firmwareState().includes('Файл змінився') && byId('firmwareFile').files.length === 0,
            'a file rebuilt after it was chosen is explained, and the text stays');

        firmware.returned = true;
        await window.fetchFirmwareInfo();
        addResult(firmwareState().includes('Файл змінився'), 'an older rollback does not hide why the new file was refused');
        firmware.returned = false;

        const beforeSignIn = uploads.length;
        const expired = window.updateFirmware(new File(['x'], 'esp_zigbee_gateway.bin'));
        await waitFor(() => uploads.length === beforeSignIn + 1, 1000, 'upload with an expired session');
        auth.authenticated = false;
        uploads[beforeSignIn].finish(401, 'unauthorized');
        await expired;
        await waitFor(overlayShown, 2000, 'login form after a refused upload');
        const reloadsBefore = reloads;
        submitAuthForm('second password');
        await waitFor(() => !overlayShown(), 2000, 'login after a refused upload');
        addResult(firmwareState().includes('Увійдіть') && reloads === reloadsBefore, 'an expired session asks to sign in and keeps the reason');

        const request = new originalXhr();
        request.open('GET', 'index.html', false);
        request.send();
        const realPage = new DOMParser().parseFromString(request.responseText, 'text/html');
        addResult(['firmwareVersion', 'firmwareState', 'firmwareFile', 'firmwareProgress', 'firmwareBtn'].every((id) => realPage.getElementById(id)),
            'the real page has every element of the update block');
        window.XMLHttpRequest = originalXhr;
        window.confirm = originalConfirm;

        const ws = MockWebSocket.instances[0];
        ws.emitJson({
            version: 1,
            seq: 7,
            ts: 1700001000,
            type: 'lqi_update',
            data: {
                neighbors: [{
                    short_addr: 4097,
                    name: 'Lamp A',
                    lqi: 150,
                    rssi: null,
                    quality: 'warn',
                    direct: true,
                    source: 'mgmt_lqi',
                    updated_ms: 1000,
                }],
                source: 'mgmt_lqi',
                updated_ms: 1000,
            },
        });
        await waitFor(() => document.querySelectorAll('#lqiTableBody tr').length === 1, 2000, 'lqi table render');
        addResult(true, 'ws lqi_update contract rendered');
        await waitFor(() => {
            const badge = document.getElementById('lqiRssiInfoBadge');
            return badge && badge.style.display !== 'none' && badge.textContent.includes('no RSSI in Mgmt LQI');
        }, 1500, 'mgmt_lqi badge');
        addResult(true, 'mgmt_lqi RSSI badge rendered');

        window.renderLqiTable(
            [{
                short_addr: 0x2002,
                name: 'Weak End Device',
                lqi: 60,
                rssi: -90,
                quality: 'bad',
                direct: false,
                source: 'neighbor_table',
                updated_ms: 1000,
            }],
            { source: 'neighbor_table', updated_ms: 1000 }
        );
        await waitFor(() => document.querySelector('.lqi-weak-badge') !== null, 1500, 'weak link badge');
        addResult(true, 'weak-link badge rendered for low LQI');

        const staleBadge = document.getElementById('lqiStaleBadge');
        window.updateLqiMeta({ source: 'mgmt_lqi', updated_ms: 2000 });
        await waitFor(() => staleBadge && staleBadge.textContent === 'fresh', 1000, 'fresh badge');
        const originalDateNow = Date.now;
        Date.now = () => originalDateNow() + 65000;
        window.updateLqiMeta({ source: 'mgmt_lqi', updated_ms: 2000 });
        await waitFor(() => staleBadge && staleBadge.textContent === 'stale', 1000, 'stale badge');
        Date.now = originalDateNow;
        window.updateLqiMeta({ source: 'mgmt_lqi', updated_ms: 3000 });
        await waitFor(() => staleBadge && staleBadge.textContent === 'fresh', 1000, 'fresh after update');
        addResult(true, 'LQI age stale/fresh branch covered');

        window.maybeAutoRefreshLqi();
        await waitFor(() => submittedJobTypes.includes('lqi_refresh'), 3000, 'auto lqi refresh job');
        addResult(true, 'LQI auto-refresh branch covered');

        window.scanWifi();
        await waitFor(() => document.getElementById('wifi-scan-results').textContent.includes('TestNet-A'), 3000, 'wifi scan render');
        addResult(true, 'wifi scan job contract rendered');

        const onlineFetch = window.fetch;
        let lostPolls = 0;
        window.fetch = async (url, options = {}) => {
            if (/\/jobs\/\d+$/.test(String(url)) && lostPolls < 2) {
                lostPolls++;
                throw new TypeError('Failed to fetch');
            }
            return onlineFetch(url, options);
        };
        document.getElementById('wifi-scan-results').innerHTML = '';
        window.scanWifi();
        await waitFor(() => document.getElementById('wifi-scan-results').textContent.includes('TestNet-A'), 4000, 'scan after lost polls');
        window.fetch = onlineFetch;
        addResult(lostPolls === 2, 'wifi scan survives a short connection loss');

        const shownState = (on) => {
            window.renderDevices([{ short_addr: 0x1001, name: 'Lamp A', on }]);
            const badge = document.querySelector('#deviceList .dev-state');
            return `${badge.className} ${badge.textContent}`;
        };
        addResult(shownState(true) === 'dev-state dev-state-on Увімкнено' &&
            shownState(false) === 'dev-state dev-state-off Вимкнено' &&
            shownState(null) === 'dev-state dev-state-unknown Стан невідомий' &&
            shownState(undefined) === 'dev-state dev-state-unknown Стан невідомий', 'device list shows on, off and unknown state');

        const controlBodies = [];
        const beforeControlFetch = window.fetch;
        window.fetch = async (url, options = {}) => {
            if (!/\/control$/.test(String(url))) return beforeControlFetch(url, options);
            controlBodies.push(options.body);
            return new Response(JSON.stringify({ status: 'ok' }), { status: 200 });
        };
        document.querySelector('#deviceList .btn-on').click();
        document.querySelector('#deviceList .btn-off').click();
        await waitFor(() => controlBodies.length === 2, 2000, 'control requests');
        window.fetch = beforeControlFetch;
        addResult(controlBodies.join() === '{"addr":4097,"cmd":1},{"addr":4097,"cmd":0}', 'commands leave the endpoint to the gateway');

        const lampB = (level, on = true) => window.renderDevices([
            { short_addr: 0x1001, name: 'Lamp A', on: true }, { short_addr: 0x1002, name: 'Lamp B', on, level }]);
        const slider = () => document.querySelector('#deviceList .dev-level input');
        const percents = [1, 2, 127, 254].map((level) => { lampB(level); return `${slider().value} ${slider().nextSibling.textContent}`; });
        addResult(percents.join() === '1 1%,1 1%,50 50%,100 100%' && document.querySelectorAll('#deviceList .dev-level').length === 1,
            'only a lamp with brightness has a slider');

        controlBodies.length = 0;
        window.fetch = async (url, options = {}) => {
            if (!/\/control$/.test(String(url))) return beforeControlFetch(url, options);
            controlBodies.push(options.body);
            return new Response(JSON.stringify({ status: 'ok' }), { status: 200 });
        };
        const move = (value) => { slider().value = value; slider().dispatchEvent(new Event('input')); };
        slider().dispatchEvent(new PointerEvent('pointerdown'));
        const held = slider();
        move(30);
        lampB(200);
        const kept = slider() === held && held.nextSibling.textContent === '30%' && controlBodies.length === 0;
        window.dispatchEvent(new PointerEvent('pointerup'));
        slider().dispatchEvent(new Event('change'));
        await waitFor(() => slider() !== held, 2000, 'list after the slider is released');
        addResult(kept && slider().value === '30' && controlBodies.join() === '{"addr":4098,"level":76}',
            'a device list does not take the slider away, the brightness is sent once');
        lampB(76); // the lamp has reported it
        lampB(200);
        addResult(slider().value === '79', 'an old brightness is ignored only until the lamp reports the new one');

        controlBodies.length = 0;
        const scrolled = slider();
        scrolled.dispatchEvent(new PointerEvent('pointerdown'));
        move(90);
        window.dispatchEvent(new PointerEvent('pointercancel'));
        scrolled.value = 90;
        scrolled.dispatchEvent(new Event('change'));
        await sleep(150);
        addResult(controlBodies.length === 0 && slider().value === '79' && slider().nextSibling.textContent === '79%',
            'scrolling the page over the slider does not change the brightness');
        slider().focus();
        lampB(127);
        addResult(document.activeElement === slider() && slider().value === '50', 'the slider keeps the keyboard focus');
        controlBodies.length = 0;
        [1, 100].forEach((value) => { move(value); slider().dispatchEvent(new Event('change')); });
        await waitFor(() => controlBodies.length === 2, 2000, 'brightness requests');
        window.fetch = beforeControlFetch;
        addResult(controlBodies.join() === '{"addr":4098,"level":3},{"addr":4098,"level":254}', 'the slider covers the whole range');

        const notice = byId('setupNotice');
        const setupState = () => ({
            notice: notice.offsetHeight > 0,
            saved: byId('setupNoticeSaved').offsetHeight > 0,
            locked: ['#deviceList .btn-on', '#deviceList .btn-off', '#permitJoinBtn'].map((sel) => document.querySelector(sel).disabled).join(),
        });
        const showSetup = async (active, saved) => {
            Object.assign(healthPayload.data.wifi, { fallback_ap_active: active, sta_connected: !active, network_saved: saved });
            window.fetchHealth();
            await sleep(50);
            const shown = JSON.stringify(setupState());
            window.renderDevices([{ short_addr: 0x1001, name: 'Lamp A' }]); // a list that arrives later
            return shown === JSON.stringify(setupState()) ? shown : 'a later device list changes the buttons';
        };
        addResult(JSON.stringify(setupState()) === '{"notice":false,"saved":false,"locked":"false,false,false"}', 'no setup notice in normal mode');
        addResult(await showSetup(true, true) === '{"notice":true,"saved":true,"locked":"true,true,true"}' &&
            notice.textContent.includes('Режим налаштування: Zigbee вимкнено'), 'setup mode is explained and device buttons are off');
        lampB(127);
        addResult(slider().disabled, 'the slider is off in setup mode');
        const sentBefore = controlBodies.length;
        document.querySelector('#deviceList .btn-on').click();
        addResult(controlBodies.length === sentBefore, 'no command is sent in setup mode');
        addResult(await showSetup(true, false) === '{"notice":true,"saved":false,"locked":"true,true,true"}',
            'without a saved network the page does not promise to return by itself');
        addResult(byId('setupExitBtn').offsetHeight === 0, 'without a saved network there is no exit button');

        await showSetup(true, true);
        const beforeExitFetch = window.fetch;
        const exitJobs = [];
        let exitFails = true;
        window.fetch = async (url, options = {}) => {
            if (!/\/jobs$/.test(String(url))) return beforeExitFetch(url, options);
            exitJobs.push(options.body);
            return exitFails ? new Response('{}', { status: 503 }) : beforeExitFetch(url, options);
        };
        const exitText = () => byId('setupExitState').textContent;
        byId('setupExitBtn').click();
        await waitFor(() => exitText() !== '', 2000, 'refused exit');
        addResult(exitText().startsWith('Не вдалося') && !byId('setupExitBtn').disabled, 'a failed exit is reported and can be repeated');
        exitFails = false;
        byId('setupExitBtn').click();
        await waitFor(() => exitText() !== '', 3000, 'exit');
        addResult(exitJobs.join() === '{"type":"reboot"},{"type":"reboot"}' && exitText().startsWith('Шлюз перезапускається') &&
            byId('setupExitBtn').disabled, 'exit restarts the gateway and tells how to reach it again');
        window.fetch = beforeExitFetch;

        // The gateway restarted, and this tab meets it again only in the next setup mode.
        auth.authenticated = false;
        window.fetchStatus();
        await waitFor(overlayShown, 2000, 'login after exit');
        submitAuthForm(auth.password);
        await waitFor(() => !overlayShown(), 2000, 'signed in after exit');
        await sleep(50);
        addResult(byId('setupExitBtn').offsetHeight > 0 && !byId('setupExitBtn').disabled && exitText() === '',
            'the exit button works again in a later setup mode');

        window.fetch = async (url, options = {}) => {
            if (/\/jobs\/\d+$/.test(String(url))) throw new TypeError('Failed to fetch');
            return beforeExitFetch(url, options);
        };
        byId('setupExitBtn').click();
        await waitFor(() => exitText() !== '', 2000, 'exit without an answer');
        addResult(exitText().startsWith('Шлюз перезапускається'), 'a connection lost by the restart is not shown as a failure');
        window.fetch = beforeExitFetch;

        window.resetPermitJoinButton();
        addResult(byId('permitJoinBtn').disabled, 'the end of joining does not unlock Permit Join in setup mode');
        addResult(await showSetup(false, true) === '{"notice":false,"saved":false,"locked":"false,false,false"}', 'normal mode brings the buttons back');
        addResult(exitText() === '' && !byId('setupExitBtn').disabled, 'the exit button is ready for the next setup mode');

        const beforePermitFetch = window.fetch;
        window.fetch = async (url, options = {}) => (/\/permit_join$/.test(String(url))
            ? new Response('{"status":"ok"}', { status: 200 }) : beforePermitFetch(url, options));
        window.permitJoin();
        await waitFor(() => byId('permitJoinBtn').disabled, 1000, 'joining');
        window.fetch = beforePermitFetch;
        await showSetup(false, true);
        addResult(byId('permitJoinBtn').disabled, 'a health update does not unlock Permit Join while joining');
        window.resetPermitJoinButton();
        addResult(!byId('permitJoinBtn').disabled, 'Permit Join is available again after joining');
        const page = await (await originalFetch('index.html')).text();
        addResult(new DOMParser().parseFromString(page, 'text/html').getElementById('setupNotice').isEqualNode(freshNotice),
            'this harness has the same setup notice as the page');

        const evil = `"><img src=x onerror="window.__xss=1"><b id='xss'>'); window.__xss=1; ('`;
        window.fetch = ((inner) => async (url, options = {}) => {
            const resp = await inner(url, options);
            if (!/\/jobs\/\d+$/.test(String(url))) return resp;
            return new Response(JSON.stringify({
                status: 'ok',
                data: { state: 'succeeded', done: true, result: { networks: [{ ssid: evil, rssi: -40, auth: 3 }] } },
            }), { status: 200 });
        })(window.fetch);
        window.scanWifi();
        await waitFor(() => document.getElementById('wifi-scan-results').textContent.includes('onerror'), 3000, 'evil ssid render');
        await sleep(100);
        // Render last and check synchronously: background refreshes redraw these blocks.
        window.renderDevices([{ short_addr: 0x3003, name: evil }]);
        window.renderLqiTable(
            [{ short_addr: 0x3003, name: evil, lqi: 40, rssi: -95, quality: 'bad', direct: true, source: 'neighbor_table', updated_ms: 1 }],
            { source: 'neighbor_table', updated_ms: 1 }
        );
        const strong = document.querySelector('#deviceList strong');
        const injected = document.querySelectorAll('img, #xss').length;
        addResult(injected === 0 && !window.__xss, 'device and network names are not interpreted as HTML');
        addResult(strong.textContent === evil, 'special characters in a name are shown as is');
        ['#lqiTableBody', '#lqiGraph', '#lqiHints'].forEach((sel) => {
            addResult(document.querySelector(sel).textContent.includes('onerror'), `${sel} shows the name as text`);
        });
        document.querySelector('#deviceList .btn-edit').click();
        addResult(document.getElementById('editNameInput').value === evil && !window.__xss, 'edit dialog receives the exact name');
        await sleep(200);
        addResult(!window.__xss, 'no injected script has run');

        await sleep(50);
        addResult(true, 'All browser e2e contracts passed');
    }

    document.getElementById('run').addEventListener('click', () => {
        runContracts().catch((err) => addResult(false, err.message || String(err)));
    });

    window.addEventListener('load', () => {
        runContracts().catch((err) => addResult(false, err.message || String(err)));
    });
})();
