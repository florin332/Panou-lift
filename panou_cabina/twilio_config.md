# Configurare Twilio de la zero

Acest ghid descrie configurarile Twilio pentru functiile din [twilio.md](twilio.md). Codul functiilor se copiaza din acel fisier; acest ghid acopera resursele, permisiunile, variabilele, Assets si rutarea apelurilor.

Valorile de forma `<...>` sunt valori de completat. Nu salva in document tokenuri, parole SIP, Auth Token, chei API sau numere personale. La recrearea Functions Service, Twilio poate genera un alt domeniu; foloseste domeniul afisat de consola in toate URL-urile.

## 1. Cerinte cont

1. Cont Twilio activ, cu Voice disponibil si metoda de plata configurata. Apelurile de test catre telefoane reale pot fi taxate; conturile trial pot avea restrictii pentru destinatii si Caller ID.
2. Selecteaza regiunea `US1` pentru resursele de mai jos, daca nu ai un motiv sa folosesti alta regiune. Pastreaza aceeasi regiune pentru Functions si Sync.
3. Cumpara sau configureaza un numar Twilio cu capabilitate Voice pentru `CALLER_ID`. Numarul trebuie sa fie in format E.164, de exemplu `+40...`. Nu folosi un numar personal in document.
4. Stabileste numerele tehnicienilor in format E.164. `TEHNICIAN_1` este principal; `TEHNICIAN_2` este optional, ca rezerva.

## 2. Sync Service si Map

Cooldown-urile sunt pastrate in Sync Map, nu in memoria temporara a unei instante Function.

1. In Twilio Console, deschide **Sync > Services** si creeaza un serviciu cu numele `panou-lift-cooldown`.
2. In serviciu, deschide **Maps** si creeaza un Map cu unique name `cooldowns`. Lasa TTL-ul Map-ului necompletat; codul seteaza TTL per item.
3. Copiaza SID-urile create in Environment Variables ca `SYNC_SERVICE_SID` si `SYNC_MAP_SID`.
4. Pentru contul documentat in prezent, SID-urile sunt:

| Variabila | Valoare curenta |
| --- | --- |
| `SYNC_SERVICE_SID` | `IS4b06037569ff7a8c61e584b31a5ac83e` |
| `SYNC_MAP_SID` | `MP971bb73951f3bd4899142e0440a58e1d` |

La un cont nou, foloseste SID-urile nou create, nu valorile de mai sus. Cheile create automat de functii sunt `defect-lift1` ... `defect-lift3` si `pasager-lift1` ... `pasager-lift3`; codul aplica TTL de 120, respectiv 60 secunde.

## 3. Functions Service

1. Creeaza un **Functions Service** in regiunea aleasa. Numele curent este `alerte-ascensoare`; domeniul afisat acum este `alerte-ascensoare-6132.twil.io`. Domeniul poate fi diferit intr-un cont nou.
2. Creeaza urmatoarele Functions si seteaza Visibility exact astfel:

| Path | Visibility | Scop |
| --- | --- | --- |
| `/apel-inapoi` | Protected | Apel invers al tehnicianului catre lift |
| `/whisper-confirm` | Protected | Mesaj si confirmare DTMF pentru tehnician |
| `/defect-status` | Protected | Callback Twilio pentru esec/escaladare defect |
| `/defect-call` | Public | Trigger de defect de la camera/PC, protejat de tokenul aplicatiei in header |
| `/apel-pasager` | Protected | Apel SIP al pasagerului si legatura catre tehnician |

`Public` la `/defect-call` este necesar pentru clientul camerei care nu semneaza cereri Twilio; functia trebuie sa verifice `x-api-key` si `lift`. Nu face publice celelalte endpoint-uri. Copiaza implementarea corespunzatoare din sectiunea cu acelasi nume din [twilio.md](twilio.md).

### Environment Variables

Adauga variabilele la **Settings & More > Environment Variables** ale Functions Service. Variabilele sunt disponibile in `context` pentru toate functiile serviciului.

| Key | Valoare de setat |
| --- | --- |
| `TEHNICIAN_1` | Numarul principal, E.164 |
| `TEHNICIAN_2` | Numarul de rezerva, E.164; optional |
| `CALLER_ID` | Numar Twilio Voice-capable sau Caller ID verificat, E.164 |
| `SIP_DOMAIN` | `sip-69t.sip.twilio.com`; optional in cod, exista fallback la acest domeniu |
| `TOKEN_LIFT1` | Token aleatoriu lung, unic pentru lift 1 |
| `TOKEN_LIFT2` | Token aleatoriu lung, unic pentru lift 2 |
| `TOKEN_LIFT3` | Token aleatoriu lung, unic pentru lift 3 |
| `SYNC_SERVICE_SID` | SID-ul Sync Service creat mai sus |
| `SYNC_MAP_SID` | SID-ul Sync Map creat mai sus |

Pastreaza secretul fiecarui token in afara repository-ului. Nu trimite tokenurile in query string; clientul trebuie sa le transmita in headerul `x-api-key`. Nu folosi vechea variabila `SECRET_KEY` JSON: codul actual citeste `TOKEN_LIFT1`, `TOKEN_LIFT2` si `TOKEN_LIFT3`.

In pagina Environment Variables lasa activa optiunea **Add my Twilio Credentials (ACCOUNT_SID) and (AUTH_TOKEN) to ENV**, deoarece codul foloseste `context.getTwilioClient()`. Nu copia Auth Token intr-un fisier sau in firmware. `DOMAIN_NAME` este furnizat automat de runtime-ul Twilio.

## 4. Assets audio

In **Functions & Assets > Assets**, incarca fisierele audio folosite de cod, cu numele si literele mici/underscore exact ca mai jos. Seteaza Assets pe `Public`, astfel incat Twilio sa le poata reda prin URL.

- `apelare.mp3`
- `ocupat.mp3`
- `legatura.mp3`
- `inapoi.mp3`
- `pasager_lift1.mp3`, `pasager_lift2.mp3`, `pasager_lift3.mp3`
- `defect_lift1.mp3`, `defect_lift2.mp3`, `defect_lift3.mp3`
- `confirmare_lift1.mp3`, `confirmare_lift2.mp3`, `confirmare_lift3.mp3`

Verifica fiecare URL la `https://<DOMAIN_NAME>/<nume-fisier>` si confirma ca fisierul se reda. Nu pune tokenuri sau informatii personale in mesajele audio.

## 5. SIP Domain si credentiale

Configuratia curenta documentata foloseste SIP Domain-ul `sip-69t.sip.twilio.com` (afisat si ca `SIP 69T`). Intr-un cont nou, creeaza sau selecteaza un SIP Domain disponibil, apoi foloseste domeniul efectiv in setarea `SIP_DOMAIN` si in configuratia camerelor.

1. Activeaza Voice Authentication si asociaza o Credential List numita `Camere lifturi`.
2. Creeaza credentialele SIP `lift1`, `lift2` si `lift3`, cu parole generate separat. Nu reutiliza tokenurile `TOKEN_LIFT*` ca parole SIP.
3. Configureaza Primary Call Control pentru apeluri SIP primite ca **HTTP POST** la `https://<DOMAIN_NAME>/apel-pasager`.
4. `From` al apelului trebuie sa identifice utilizatorul ca `sip:lift1@<SIP_DOMAIN>`, `sip:lift2@...` sau `sip:lift3@...`; `/apel-pasager` respinge identitati care nu corespund formatului asteptat.

Setarile SIP de pe camera OpenIPC (username, parola SIP, server si URI local) se configureaza separat pe dispozitiv. Acest ghid nu include parolele si nu inlocuieste configurarea firmware-ului OpenIPC.

## 6. Numarul Twilio si webhook-ul inbound

Pentru apel invers de la tehnician, configureaza numarul Twilio cu Voice webhook **HTTP POST** la `https://<DOMAIN_NAME>/apel-inapoi`. Daca apelul invers nu este folosit, aceasta rutare poate ramane neconfigurata.

`/defect-status` si `/whisper-confirm` sunt apelate de fluxurile TwiML/API din functii; nu le seta ca webhook-uri directe pe numarul Twilio. Apelul pasagerului intra prin SIP Domain, nu prin numarul PSTN.

## 7. Salvare, deploy si verificare

1. Salveaza fiecare Function dupa introducerea codului.
2. Verifica Visibility pentru toate cele cinci cai si confirma Environment Variables.
3. Apasa **Deploy All** si asteapta ca consola sa afiseze `Latest version is deployed`.
4. Testeaza separat fiecare lift; endpoint-ul `/defect-call` initiaza un apel real si poate genera costuri. Foloseste testul PowerShell din [twilio.md](twilio.md) si tokenul corespunzator liftului.
5. Interpreteaza raspunsul HTTP: `200 OK` inseamna ca Twilio a acceptat crearea apelului; `401` indica autentificare invalida; `429` indica cooldown activ. Confirma rezultatul apelului in Call Logs si Functions Logs.
6. Pentru functionarea end-to-end SIP, verifica in plus inregistrarea camerei si apelarea catre SIP Domain. Testul `/defect-call` de pe PC nu verifica fluxul audio SIP al pasagerului.

## 8. Limita integrarii cu placa Marble

Proiectul PlatformIO foloseste GroundStudio Marble Pico (RP2040) si W5500 prin `Ethernet_Generic`. Firmware-ul curent nu contine un client Twilio. Pentru alerta din camera/placa trebuie implementat un client HTTPS/TLS care trimite `POST https://<DOMAIN_NAME>/defect-call?lift=liftN` cu header `x-api-key`; certificatul TLS trebuie validat. Nu instala si nu introduce in firmware Twilio Auth Token, ACCOUNT SID sau parole REST. Testarea de pe PC nu necesita instalarea unui SDK pe placa.
