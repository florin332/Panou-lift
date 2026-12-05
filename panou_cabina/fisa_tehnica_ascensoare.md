# Fișă Tehnică: Sistem Apelare Urgență & Defect Ascensoare (3 Lifturi)

## 1. Arhitectura Sistemului
- **Hardware central:** Placă **RP2040 + Ethernet W5500** (`192.168.2.150`), conectată prin **6 intrări optocuplate** la panourile celor 3 ascensoare.
- **Terminale audio/SIP:** 3 camere **OpenIPC** (`ssc30kq_ultimate`, build `2026-10-30`) cu client SIP nativ în `majestic`:
  - **Lift 1:** `192.168.2.180` (user SIP: `lift1`)
  - **Lift 2:** `192.168.2.181` (user SIP: `lift2`)
  - **Lift 3:** `192.168.2.182` (user SIP: `lift3`)
- **Centrală Cloud & VoIP:** **Twilio** (Serverless Functions + Assets `.mp3` + SIP Domain + Număr local RO `+40...`).

---

## 2. Configurare Twilio

### A. Date cont și domenii
- **Serviciu Serverless:** `alerte-ascensoare-6132.twil.io`
- **Domeniu SIP:** `sip-69t.sip.twilio.com` (`SIP 69T`)
  - **Primary Call Control (Webhook HTTP POST):** `https://alerte-ascensoare-6132.twil.io/apel-pasager`
  - **Voice Authentication & SIP Registration:** Enabled, legate la Credential List **`Camere lifturi`** (`lift1`, `lift2`, `lift3`).
- **Cheie securitate HTTP defecte:** `CheiaMeaSecreta2026`
- **Tehnicieni (ordine escaladare):**
  1. Tehnician 1 (Principal): `+40740317707`
  2. Tehnician 2 (Rezervă): `+407YYYYYYYY` *(de completat)*
- **Caller ID (număr local Twilio RO):** `+40XXXXXXXXX` *(de completat)*

### B. Fișiere Audio în Assets (toate setate pe `Public`)
1. `apelare.mp3` — redat pasagerului în cabină la inițierea apelului.
2. `ocupat.mp3` — redat pasagerului dacă niciun tehnician nu răspunde.
3. `legatura.mp3` — redat tehnicianului după confirmarea cu tasta `1` la apel pasager.
4. `pasager_lift1.mp3`, `pasager_lift2.mp3`, `pasager_lift3.mp3` — alertă vocală către tehnician pentru pasager blocat.
5. `defect_lift1.mp3`, `defect_lift2.mp3`, `defect_lift3.mp3` — alertă vocală către tehnician pentru defect tehnic.
6. `confirmare_lift1.mp3`, `confirmare_lift2.mp3`, `confirmare_lift3.mp3` — confirmare preluare defect după tasta `1`.
7. `inapoi.mp3` — meniu apel invers (înghețat momentan; se va activa cu DDNS în locația finală).

### C. Funcții Twilio Serverless (toate setate pe `Public`)

#### 1. `/apel-pasager`
```javascript
exports.handler = function(context, event, callback) {
  const twiml = new Twilio.twiml.VoiceResponse();
  const baseUrl = `https://${context.DOMAIN_NAME}`;
  const fromUri = event.From || '';
  const step = parseInt(event.step || '0', 10);
  const dialStatus = event.DialCallStatus;

  if (dialStatus === 'completed' || dialStatus === 'canceled') {
    twiml.hangup();
    return callback(null, twiml);
  }

  let numeLift = 'lift1';
  if (fromUri.includes('lift1')) numeLift = 'lift1';
  else if (fromUri.includes('lift2')) numeLift = 'lift2';
  else if (fromUri.includes('lift3')) numeLift = 'lift3';

  const tehnicieni = [
    '+40740317707',
    '+407YYYYYYYY'
  ];

  if (step === 0) {
    twiml.play(`${baseUrl}/apelare.mp3`);
  }

  if (step >= tehnicieni.length) {
    twiml.play(`${baseUrl}/ocupat.mp3`);
    twiml.hangup();
    return callback(null, twiml);
  }

  const dial = twiml.dial({
    callerId: '+40XXXXXXXXX',
    timeout: 25,
    answerOnBridge: true,
    action: `/apel-pasager?step=${step + 1}`
  });

  dial.number({
    url: `/whisper-confirm?lift=${numeLift}&tip=pasager`
  }, tehnicieni[step]);

  return callback(null, twiml);
};
```

#### 2. `/defect-call`
```javascript
exports.handler = async function(context, event, callback) {
  if (event.key !== 'CheiaMeaSecreta2026') {
    return callback(null, 'Acces neautorizat');
  }

  const client = context.getTwilioClient();
  const baseUrl = `https://${context.DOMAIN_NAME}`;
  const lift = event.lift || 'lift1';
  const step = parseInt(event.step || '0', 10);
  const callStatus = event.CallStatus;

  if (callStatus) {
    if (['no-answer', 'busy', 'failed', 'canceled'].includes(callStatus)) {
      // Continua escaladarea catre step + 1
    } else {
      return callback(null, 'Apel finalizat');
    }
  }

  const tehnicieni = [
    '+40740317707',
    '+407YYYYYYYY'
  ];

  if (step >= tehnicieni.length) {
    return callback(null, 'Toti tehnicienii au fost apelati');
  }

  try {
    await client.calls.create({
      url: `${baseUrl}/whisper-confirm?lift=${encodeURIComponent(lift)}&tip=defect&step=${step}`,
      statusCallback: `${baseUrl}/defect-call?key=CheiaMeaSecreta2026&lift=${encodeURIComponent(lift)}&step=${step + 1}`,
      statusCallbackEvent: ['completed'],
      timeout: 25,
      to: tehnicieni[step],
      from: '+40XXXXXXXXX'
    });
    return callback(null, 'OK');
  } catch (err) {
    return callback(err);
  }
};
```

#### 3. `/whisper-confirm`
```javascript
const https = require('https');

exports.handler = function(context, event, callback) {
  const twiml = new Twilio.twiml.VoiceResponse();
  const baseUrl = `https://${context.DOMAIN_NAME}`;
  
  const rawLift = (event.lift || 'lift1').toLowerCase();
  const lift = ['lift1', 'lift2', 'lift3'].includes(rawLift) ? rawLift : 'lift1';
  
  const tip = event.tip || 'pasager';
  const step = parseInt(event.step || '0', 10);
  const digits = event.Digits;

  if (digits === '1') {
    if (tip === 'pasager') {
      twiml.play(`${baseUrl}/legatura.mp3`);
    } else {
      twiml.play(`${baseUrl}/confirmare_${lift}.mp3`);
      twiml.hangup();
    }
    return callback(null, twiml);
  }

  if (event.retry === '1') {
    if (tip === 'defect') {
      const nextUrl = `${baseUrl}/defect-call?key=CheiaMeaSecreta2026&lift=${lift}&step=${step + 1}`;
      https.get(nextUrl, () => {
        twiml.hangup();
        return callback(null, twiml);
      }).on('error', () => {
        twiml.hangup();
        return callback(null, twiml);
      });
      return;
    } else {
      twiml.hangup();
      return callback(null, twiml);
    }
  }

  const fisierAlerta = (tip === 'pasager')
    ? `${baseUrl}/pasager_${lift}.mp3`
    : `${baseUrl}/defect_${lift}.mp3`;

  const gather = twiml.gather({
    numDigits: 1,
    action: `/whisper-confirm?lift=${lift}&tip=${tip}&step=${step}&retry=1`,
    timeout: 8
  });
  gather.play(fisierAlerta);

  twiml.redirect(`/whisper-confirm?lift=${lift}&tip=${tip}&step=${step}&retry=1`);
  return callback(null, twiml);
};
```

#### 4. `/apel-inapoi` (înghețat pentru testele cu DDNS din locația finală)
```javascript
exports.handler = function(context, event, callback) {
  const twiml = new Twilio.twiml.VoiceResponse();
  const baseUrl = `https://${context.DOMAIN_NAME}`;
  const caller = event.From || '';
  const digits = event.Digits;

  const numereAutorizate = [
    '+40740317707',
    '+407YYYYYYYY'
  ];

  const esteAutorizat = numereAutorizate.some(nr => caller.includes(nr.replace('+', '')));
  if (!esteAutorizat) {
    twiml.reject({ reason: 'rejected' });
    return callback(null, twiml);
  }

  if (digits === '1' || digits === '2' || digits === '3') {
    const domeniu = 'sip-69t' + '.sip.twilio.com';
    const dial = twiml.dial({ timeout: 20 });
    dial.sip(`sip:lift${digits}@${domeniu}`);
    return callback(null, twiml);
  }

  const gather = twiml.gather({
    numDigits: 1,
    action: '/apel-inapoi',
    timeout: 8
  });

  gather.play(`${baseUrl}/inapoi.mp3`);

  twiml.hangup();
  return callback(null, twiml);
};
```

---

## 3. Configurare Camere OpenIPC (`majestic`)

### A. Comenzi CLI pe fiecare cameră (`lift1`, `lift2`, `lift3`)
```bash
cli -s .sip.enabled true
cli -s .sip.server sip-69t.sip.twilio.com
cli -s .sip.username lift1
cli -s .sip.password "PAROLA_SIP"
cli -s .sip.localUri "sip:lift1@sip-69t.sip.twilio.com"
cli -s .sip.callTarget "sip:dispecer@sip-69t.sip.twilio.com"
cli -s .sip.ringSeconds 65
cli -s .sip.doRegister true
```

### B. Endpoint-uri HTTP locale pe cameră (port `80`, fără parolă din LAN)
- Inițiere apel pasager: `POST /api/v1/sip/call`
- Închidere apel: `POST /api/v1/sip/hangup`
- Stare SIP: `GET /api/v1/sip/status`
- Trigger alertă defect: `GET /cgi-bin/defect.cgi`

### C. Script `/var/www/cgi-bin/defect.cgi` (se schimbă `lift=lift1` pe fiecare cameră)
```bash
#!/bin/sh
echo "Content-type: text/plain"
echo ""
DOM="alerte-ascensoare-6132.twil.io"
curl -s "https://${DOM}/defect-call?key=CheiaMeaSecreta2026&lift=lift1"
```

---

## 4. Cablare și Cod RP2040 + W5500

### A. Pinout RP2040
- **SPI0 (W5500):** `MISO=GP16`, `CS=GP17`, `SCK=GP18`, `MOSI=GP19`, `RST=GP20`
- **Intrări optocuplate (Active LOW cu `INPUT_PULLUP`):**
  - `GP2`: Pasager Lift 1 -> `POST http://192.168.2.180/api/v1/sip/call`
  - `GP3`: Defect Lift 1 -> `GET http://192.168.2.180/cgi-bin/defect.cgi`
  - `GP4`: Pasager Lift 2 -> `POST http://192.168.2.181/api/v1/sip/call`
  - `GP5`: Defect Lift 2 -> `GET http://192.168.2.181/cgi-bin/defect.cgi`
  - `GP6`: Pasager Lift 3 -> `POST http://192.168.2.182/api/v1/sip/call`
  - `GP7`: Defect Lift 3 -> `GET http://192.168.2.182/cgi-bin/defect.cgi`

### B. Cod Arduino/C++ (RP2040 + W5500)
```cpp
#include <SPI.h>
#include <Ethernet.h>

byte mac[] = { 0xDE, 0xAD, 0xBE, 0xEF, 0xFE, 0x01 };
IPAddress localIP(192, 168, 2, 150);
IPAddress gateway(192, 168, 2, 1);
IPAddress subnet(255, 255, 255, 0);

IPAddress camIP[3] = {
  IPAddress(192, 168, 2, 180),
  IPAddress(192, 168, 2, 181),
  IPAddress(192, 168, 2, 182)
};

#define W5500_CS   17
#define W5500_RST  20

const uint8_t pinPasager[3] = { 2, 4, 6 };
const uint8_t pinDefect[3]  = { 3, 5, 7 };

const unsigned long DEBOUNCE_PASAGER = 500;
const unsigned long DEBOUNCE_DEFECT  = 3000;
const unsigned long COOLDOWN_PASAGER = 65000;
const unsigned long COOLDOWN_DEFECT  = 300000;

unsigned long timpStartPasager[3] = { 0, 0, 0 };
unsigned long timpStartDefect[3]  = { 0, 0, 0 };
unsigned long ultimApelPasager[3] = { 0, 0, 0 };
unsigned long ultimApelDefect[3]  = { 0, 0, 0 };
bool defectDejaRaportat[3]        = { false, false, false };

EthernetClient client;

void setup() {
  Serial.begin(115200);
  for (int i = 0; i < 3; i++) {
    pinMode(pinPasager[i], INPUT_PULLUP);
    pinMode(pinDefect[i], INPUT_PULLUP);
  }

  pinMode(W5500_RST, OUTPUT);
  digitalWrite(W5500_RST, LOW);
  delay(50);
  digitalWrite(W5500_RST, HIGH);
  delay(200);

  SPI.setRX(16);
  SPI.setCS(17);
  SPI.setSCK(18);
  SPI.setTX(19);
  SPI.begin();

  Ethernet.init(W5500_CS);
  Ethernet.begin(mac, localIP, gateway, gateway, subnet);
}

bool trimiteComandaCamera(IPAddress ipCamera, const char* metoda, const char* ruta) {
  client.setTimeout(3000);
  if (client.connect(ipCamera, 80)) {
    client.print(metoda);
    client.print(" ");
    client.print(ruta);
    client.println(" HTTP/1.1");
    client.print("Host: ");
    client.println(ipCamera);
    client.println("Content-Length: 0");
    client.println("Connection: close");
    client.println();

    unsigned long t = millis();
    while (client.connected() && millis() - t < 2000) {
      while (client.available()) client.read();
    }
    client.stop();
    return true;
  }
  client.stop();
  return false;
}

void loop() {
  unsigned long acum = millis();

  for (int i = 0; i < 3; i++) {
    if (digitalRead(pinPasager[i]) == LOW) {
      if (timpStartPasager[i] == 0) timpStartPasager[i] = acum;
      else if (acum - timpStartPasager[i] >= DEBOUNCE_PASAGER) {
        if (ultimApelPasager[i] == 0 || (acum - ultimApelPasager[i] >= COOLDOWN_PASAGER)) {
          if (trimiteComandaCamera(camIP[i], "POST", "/api/v1/sip/call")) {
            ultimApelPasager[i] = acum;
          }
        }
      }
    } else {
      timpStartPasager[i] = 0;
    }

    if (digitalRead(pinDefect[i]) == LOW) {
      if (timpStartDefect[i] == 0) timpStartDefect[i] = acum;
      else if (acum - timpStartDefect[i] >= DEBOUNCE_DEFECT) {
        if (!defectDejaRaportat[i] && (ultimApelDefect[i] == 0 || (acum - ultimApelDefect[i] >= COOLDOWN_DEFECT))) {
          if (trimiteComandaCamera(camIP[i], "GET", "/cgi-bin/defect.cgi")) {
            ultimApelDefect[i] = acum;
            defectDejaRaportat[i] = true;
          }
        }
      }
    } else {
      timpStartDefect[i] = 0;
      defectDejaRaportat[i] = false;
    }
  }
  delay(20);
}
```

---

## 5. Stadiu Curent & Următorii Pași
- **[GATA]** Apel de urgență pasager (`Camera -> Twilio -> Tehnician 1 / 2`) verificat și funcțional.
- **[GATA]** Alertă defect tehnic (`Camera CGI -> Twilio -> Tehnician 1 / 2`) verificată și funcțională.
- **[ÎNGHEȚAT]** Apel invers (`Tehnician -> Twilio -> Cabină`) — necesită DDNS / IP static + Port Forwarding (`5061-5063` UDP și `5004-5025` UDP) în locația finală.
- **[URMĂTORUL PAS]** Testarea fizică a plăcii **RP2040 + W5500** cu cele 6 intrări optocuplate și clonarea setărilor pe Camerele 2 și 3.
