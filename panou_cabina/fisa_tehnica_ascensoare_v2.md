# Fișă Tehnică Actualizată: Sistem Comunicație Urgență & Telemetrie Ascensoare (Arhitectură Distribuită pe Cabină)

## 1. Arhitectura Hardware și Topologia Rețelei

Fiecare ascensor dispune de propriul nod independent format din placa **GroundStudio Marble Pico (RP2040)** cu modul Ethernet **W5500** și o **cameră IP OpenIPC** montată în cabină. Nu există un panou centralizator; fiecare cabină comunică independent în rețeaua locală (LAN) și către serviciul cloud **Twilio**.

### Plan de adresare și identitate (propunere)

Adresele IP de mai jos sunt o propunere de alocare pentru rezervări DHCP în LAN; confirmați că sunt libere și rezervate înainte de punerea în funcțiune. MAC-urile panourilor sunt valori unice propuse, cu bitul local administrat setat; ele trebuie configurate individual pentru fiecare placă. MAC-urile camerelor se citesc de pe etichetă sau din router și nu se deduc din IP.

| Ascensor | ID logic | Panou Marble Pico (IP / MAC propus) | Cameră OpenIPC (IP / MAC fizic) | Identitate SIP în Twilio |
| :--- | :--- | :--- | :--- | :--- |
| 1 | `lift1` | `192.168.2.151` / `02:50:49:43:4F:01` | `192.168.2.180` / **de completat** | `lift1` |
| 2 | `lift2` | `192.168.2.152` / `02:50:49:43:4F:02` | `192.168.2.181` / **de completat** | `lift2` |
| 3 | `lift3` | `192.168.2.153` / `02:50:49:43:4F:03` | `192.168.2.182` / **de completat** | `lift3` |

ID-ul logic, numărul liftului și utilizatorul SIP trebuie să corespundă pe fiecare nod. Înainte de clonarea firmware-ului, înlocuiți MAC-ul implicit comun din `Config.h` cu configurare individuală per placă; nu programați aceeași adresă MAC pe toate cele trei panouri. Valorile de mai sus nu înlocuiesc verificarea rezervărilor DHCP și a MAC-urilor reale ale camerelor.

### Mapare Hardware per Cabină (`Marble Pico` / RP2040)
* **Core 0:** Stiva Ethernet W5500 (`SPI1`: MISO `GP12`, CS `GP13`, SCK `GP14`, MOSI `GP15`), motorul de evenimente (`EventEngine`), redarea audio I2S (`GP8` BCLK, `GP9` LRCLK, `GP10` DATA -> `MAX98357A`) și serverul Web UI.
* **Core 1:** Afișajele TFT `ILI9341` și cititorul de card SD pe `SPI0` (`GP16`–`GP19`, CS LCD `GP22`, CS SD `GP17`).
* **Intrări Fizice Locale:**
  * `Pins::Inputs::ALARM` (`INPUT_PULLUP`, activ `LOW`) — butonul fizic de alarmă pasager din cabină.
  * `Pins::Inputs::OVERLOAD` (`INPUT_PULLUP`, activ `LOW`) — contact suprasarcină.

### Canale TCP pe W5500 (`EthernetTransport.cpp`)
| Port TCP | Canal / Rol | Direcție | Descriere |
| :--- | :--- | :--- | :--- |
| **`2000`** | `Channel::EncoderRx` (Server) | Panou Comandă Lift $
ightarrow$ `Marble Pico` | Telemetrie cabină (poziție, direcție, ocupare, stare `ServiceState` / defect) încadrată cu CRC. |
| **`2004`** | `Channel::DeviceTx` (Server) | `Marble Pico` $
ightarrow$ Cameră OpenIPC | Canal TCP dedicat pentru declanșarea apelurilor SIP (Pasager) și a alertelor tehnice (Defect). |
| **`2005`** | `Channel::Service` (Server) | Service Box $\leftrightarrow$ `Marble Pico` | Comenzi ASCII de service (`mb_xx`) și diagnoză. |
| **`80`** | `WebUi` (Server HTTP) | Browser LAN $\leftrightarrow$ `Marble Pico` | Configurare rețea, reguli evenimente, upload audio/OTA (protejat cu HTTP Basic Auth + `Origin`). |

---

## 2. Securizarea Comunicațiilor (Eliminarea Vulnerabilităților)

**Starea implementării:** portul `2004` acceptă în firmware orice IP, iar `DeviceTx` transmite numai în sensul panou-cameră. Allowlist-ul IP, autentificarea camerei și mesajele de stare de retur descrise mai jos sunt cerințe de implementare, nu funcții existente.

### A. Securizarea Canalului Local `Marble Pico:2004` $\leftrightarrow$ `Camera OpenIPC`
1. **Eliminarea endpoint-urilor HTTP nesecurizate de pe cameră:** Camera OpenIPC nu mai expune scripturi CGI publice (`/cgi-bin/defect.cgi`) în rețeaua locală pentru declanșarea apelurilor.
2. **Conexiune TCP inițiată de cameră către `Marble Pico:2004`:** Camera se conectează ca client TCP persistent la portul `2004` al panoului din cabina proprie.
3. **Filtrare IP (de implementat):** serverul `sDeviceServer` trebuie să accepte numai IP-ul rezervat al camerei din tabel. Codul actual nu verifică `incoming.remoteIP()` și acceptă orice client; filtrarea IP este apărare suplimentară, nu autentificare suficientă.
4. **Apel SIP exclusiv pe `localhost`:** Daemonul de pe cameră apelează API-ul local `majestic` doar pe `127.0.0.1` (`http://127.0.0.1/api/v1/sip/call`) folosind autentificare HTTP Basic (`-u root:PAROLA_CAMERA`).

### B. Securizarea Webhook-ului Cloud (`Camera OpenIPC` $
ightarrow$ `Twilio /defect-call`)
1. **Eliminarea secretului din URL (`GET ?key=...`):** Secretul nu mai este hardcodat în cod și nu mai este transmis în query string (evitând expunerea în log-uri HTTP/proxy).
2. **Environment Variables + Header HTTP POST:**
   * Cheia secretă este stocată în **Twilio Console** $
ightarrow$ `Settings` $
ightarrow$ `Environment Variables` sub numele `SECRET_KEY`.
  * Folosiți un token aleatoriu distinct per cameră în header-ul `x-api-key`; nu puneți credențiale REST Twilio în scriptul camerei. Tokenul se trimite prin `HTTPS POST`, niciodată în query string.
  * Funcția validează strict tokenul și ID-ul `lift1`, `lift2` sau `lift3`. ID lipsă sau necunoscut se respinge; nu se folosește valoarea implicită `lift1` și nu se acceptă fallback din `event.key`.
3. **Rate Limiting & Protecție Financiară Twilio:**
  * Limita de **1 apel la 120 de secunde per lift** necesită stare durabilă și atomică, plus cheie idempotentă; un obiect JavaScript local funcției nu oferă limită globală între instanțe sau după cold start.
  * Webhook-urile Twilio de status/DTMF se separă de endpoint-ul camerei și se validează prin semnătura Twilio. Usage Triggers sunt notificări asincrone, nu oprire automată; `Auto-recharge` dezactivat nu constituie plafon de cheltuieli. Definiți durata maximă a apelului și blocarea apelurilor noi la prag.
  * Restricționați Geo Permissions la destinațiile necesare, inclusiv România (`+40`) dacă acesta este singurul număr apelat.

---

## 3. Analiza Comportamentului la Evenimente și Apeluri Simultane

| Scenariu Simultan | Mecanism Tehnic & Comportament | Rezultat Operațional |
| :--- | :--- | :--- |
| **Buton pasager (`ALARM`) + defect pe același lift** | Fluxul-țintă al butonului are prioritate; alerta tehnică se amână cât timp apelul pasagerului este în curs. Firmware-ul actual redă slotul de alarmă la prima apăsare și nu implementează secvența de intercom sau comenzi SIP. | Apelul pasagerului nu este dublat de alerta tehnică; alarma locală rămâne distinctă de apelarea tehnicianului. |
| **Apeluri de pasager de la ascensoare diferite** | Apelurile SIP intră într-o coadă comună Twilio. Un singur dispecer alocă următorul apel; apelurile suplimentare aud mesajul de așteptare și rămân în coadă. | Nu sunt inițiate apeluri independente și concurente către tehnician pentru fiecare cabină. |
| **3 ascensoare în defect simultan** | Debounce-ul și cooldown-ul sunt per lift, iar notificările tehnice folosesc o coadă centrală cu stare durabilă. Întârzierea eșalonată poate reduce rafalele, dar nu înlocuiește serializarea apelurilor. Numărul liftului se citește prin `ConfigurationService::liftNumber()`, nu din `SharedPanel`. | Alertele nu se pierd și nu se multiplică la reboot sau între instanțe Function. |
| **Trafic simultan pe `2000`, `2004`, `2005` și `80`** | `2004` folosește o coadă TX de 256 B; codul actual nu validează IP-ul camerei, nu citește răspunsuri pe acest canal și poate păstra bytes cât timp camera este deconectată. Acceptarea unui client nou îl închide pe cel precedent. | Nu se garantează încă ACK, stare SIP, conexiune exclusivă pe cameră sau absența comenzilor vechi; acestea sunt criterii de implementare și testare. |
| **Reboot / deconectare temporară a camerei** | Serverul panoului rămâne în ascultare, iar camera trebuie să se reconecteze și să reidentifice liftul. Comenzile expirate se elimină; nu se retransmit apeluri vechi după reconectare. | Revenire fără apeluri întârziate sau duplicate; la stare SIP necunoscută GP2 revine la starea sigură a difuzorului panoului. |

---

## 4. Implementare de Referință

### 4.1. `EthernetTransport.cpp` — Filtrare IP Cameră pe Portul `2004`
Pentru fiecare panou, allowlist-ul folosește IP-ul camerei din tabel. Conexiunile de la alte IP-uri se închid fără a înlocui clientul autorizat. La conectare, camera trimite `HELLO` cu ID-ul liftului și versiunea protocolului; panoul respinge ID-ul greșit sau o a doua sesiune neautorizată. Aceste reguli nu există încă în `EthernetTransport.cpp`, unde `acceptClient()` acceptă orice IP și înlocuiește clientul existent.

### 4.2. `EventEngine.cpp` — Prioritizare `CALL_PASSENGER` vs. `CALL_DEFECT`
Butonul de pe `GP7` este activ LOW. În firmware-ul actual, prima apăsare declanșează imediat redarea slotului de alarmă; nu există fereastră de intercom, comandă `CALL_PASSENGER`, cooldown-ul din fragmentul inițial sau control al releului. Implementați o mașină de stări:

| Stare | Comportament-țintă |
| :--- | :--- |
| `IDLE` | Prima apăsare validă redă slotul 1; nu se trimite comandă către cameră. |
| `PROMPT_PLAYING` | Se ignoră apăsările suplimentare. Continuarea se face după terminarea redării, verificată cu `AudioStorageService::playbackIdle()`. |
| `WAIT_SECOND_PRESS` | După redare începe fereastra de 10 secunde. A doua apăsare trebuie să fie distinctă, cu eliberare între apăsări. |
| `CALL_STARTING` | A doua apăsare selectează camera prin GP2 LOW și trimite `CALL_PASSENGER` cu ID unic; se așteaptă ACK. |
| `CALL_ACTIVE` | GP2 rămâne selectat pe cameră până la starea `ended`, `failed` sau timeout raportată de clientul SIP. Răspunsul HTTP „request accepted” nu dovedește că tehnicianul a răspuns. |
| `IDLE` | La timeout-ul ferestrei, eșecul apelului, încheiere sau reboot, GP2 revine la difuzorul panoului. Confirmați electric că nivelul HIGH realizează această selecție. |

Defectul se debounce-uiește per lift și nu se declanșează în timpul unui apel de pasager. Numărul liftului se obține din `ConfigurationService::liftNumber()`; nu există `state.liftNumber` în `SharedPanel`. Enumul curent este `ServiceState::{Fault, Revision, Missing, Normal}`; starea/stările care generează alertă trebuie definite explicit. `DEFECT_COOLDOWN_MS` din fragmentul anterior era declarat, dar nefolosit.

### 4.3. Script Client TCP pe Camera OpenIPC (`/usr/bin/panel_bridge.sh`)
done
Scriptul de pe cameră este responsabil de reconectarea TCP, validarea comenzilor, apelarea API-ului SIP local și raportarea ACK/stării. Nu include credențiale REST Twilio; pentru alerta tehnică folosește doar tokenul per cameră. Comanda locală `/api/v1/sip/call` trebuie verificată pe versiunea OpenIPC instalată, iar starea reală a apelului trebuie obținută din clientul SIP sau callback-ul disponibil, nu dedusă din codul HTTP al cererii.

Contract minim pe canalul `2004`:

| Mesaj | Direcție | Scop |
| :--- | :--- | :--- |
| `HELLO(liftId, protocolVersion)` | Cameră → Panou | Identificare după conectare; liftul trebuie să corespundă configurației panoului. |
| `CALL_PASSENGER(commandId)` | Panou → Cameră | Pornirea apelului SIP asociat butonului. |
| `CALL_DEFECT(commandId, defectCode)` | Panou → Cameră | Declanșarea notificării tehnice, supusă debounce/cooldown. |
| `ACK(commandId, accepted/rejected)` | Cameră → Panou | Confirmă primirea și validarea comenzii, nu preluarea apelului. |
| `CALL_STATUS(commandId, calling/active/ended/failed)` | Cameră → Panou | Actualizează starea și permite controlul releului/timeout-urilor. |

Cadrele trebuie delimitate, versionate și limitate ca dimensiune. Comenzile au ID unic și TTL; se elimină la expirare sau deconectare, nu se păstrează în coada brută de bytes pentru livrare după reconectare. Firmware-ul actual nu citește răspunsuri pe `DeviceTx` și păstrează TX cât timp clientul lipsește, deci este necesar parser RX și management de comenzi cu ACK/expirare.

### 4.4. Funcția Twilio Serverless (`/defect-call`)
Fragmentul inițial nu era deployabil: avea placeholder „Continuare logică”, nu răspundea prin `callback`, accepta implicit `lift1`, putea folosi secret din query și ținea rate limit-ul numai în memoria unei instanțe. Înlocuiți-l cu endpoint-uri și roluri separate:

1. **Declanșare defect:** `HTTPS POST` autentificat cu token per cameră; validează `liftId` și `defectCode`, aplică limitare atomică/idempotentă în stare durabilă și introduce notificarea în coada dispecerului.
2. **Apel SIP pasager:** intrarea Twilio mapează identitatea SIP autorizată la lift, anunță ascensorul și pune apelantul într-o coadă comună.
3. **Dispecer tehnician:** un singur worker/lease per coadă sună numărul local comun și redă „Apel de la ascensorul N, apăsați tasta 1 pentru preluare”. Numai DTMF `1` conectează tehnicianul la cel mai vechi apel pasager din coadă. Apelurile ulterioare aud „Așteptați, apel în curs” și așteaptă; apelul activ nu este întrerupt.
4. **Callback-uri:** DTMF, rezultat și încheiere apel folosesc webhook-uri distincte, cu validarea semnăturii Twilio. Funcția returnează răspuns TwiML valid și nu se bazează pe operații asincrone după ce a închis răspunsul.
5. **Politică operațională:** configurați timeout maxim de așteptare și de apel, retry/escaladare, idempotency, coadă separată/prioritizare pentru defecte și comportamentul la depășirea pragului financiar. Usage Trigger rămâne alarmă asincronă, nu întrerupător de facturare.

### 4.5. Criterii minime de acceptanță

- IP-ul sau `liftId` greșit este respins; camera autorizată nu este înlocuită de o conexiune neautorizată.
- Prima apăsare redă slotul 1; apăsările în timpul redării sunt ignorate. A doua apăsare cu eliberare în fereastra de 10 secunde pornește un singur apel; timeout-ul nu pornește apel.
- GP2 comută la cameră la inițiere și revine la difuzorul panoului la eșec, timeout, încheiere sau reboot.
- Deconectarea camerei nu produce apel întârziat după reconectare; ACK/status pierdut este tratat prin timeout și ID idempotent.
- Două apeluri de pasager simultane nu produc două apeluri independente către tehnician; al doilea rămâne în coadă, iar primul continuă.
- Rate limit-ul funcționează după cold start și între instanțe Twilio; replay-urile și ID-urile de lift necunoscute sunt respinse.
- Durata maximă a apelului și reacția la pragul financiar sunt testate separat; Usage Trigger nu este considerat oprire instantanee.
