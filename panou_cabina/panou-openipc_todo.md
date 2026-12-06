# Integrare Marble Pico - OpenIPC

## Scop

Acest document urmareste cerintele, deciziile si progresul integrarii intercomului dintre panoul Marble Pico (RP2040 + W5500) si camera SSC30KQ cu OpenIPC.

Nu se transmite video prin panou. Camera gestioneaza sesiunea SIP si comunicarea cu Twilio. Panoul foloseste HTTP local doar pentru control si citirea starii apelului. Confirmarea preluarii prin DTMF `1` ramane in Twilio; firmware-ul nu detecteaza si nu simuleaza tasta `1`.

## Stadiu implementare

- Implementat: client HTTP incremental in serviciul Core 0, configuratia W5500, fluxul de doua apasari si poll-ul starilor SIP.
- Implementat: ringback pe slotul `04`, revenirea releului la difuzorul panoului la `IDLE` si comutarea la camera numai la `ANSWERED`.
- Slotul `04` este rezervat; regulile audio v2 care il foloseau sunt dezactivate si mutate la slotul `03` la migrarea configuratiei.
- Configurat: debounce apel-defect 10 s; dupa 5 poll-uri SIP esuate consecutive starea devine `UNKNOWN`, ringback-ul se opreste si poll-ul continua la 1.5 s; un status valid restabileste starea raportata de camera.
- Configurat: timeout absolut apel 200 s; expirarea incheie local apelul si rearmeaza fluxul.
- Configurat: GP7 foloseste debounce de 30 ms; daca serviciul HTTP este temporar ocupat la a doua apasare, fereastra de confirmare ramane activa pentru o noua incercare.
- Basic Auth este trimis pe call/status/hangup; tokenul Base64 pentru `root:<parola camerei>` trebuie setat local ca `OPENIPC_AUTHORIZATION_BASE64` in `src/Core/Models/WebAuth.local.h`, fisier ignorat de Git. `defect.cgi` nu primeste acest header.
- Test fizic trecut: ciclul `RINGING` → `ANSWERED` → `IDLE`, inclusiv comutarea releului.
- Build-ul PlatformIO `marble` trece. Mai raman de testat ringback-ul audio si scenariile de eroare/reconectare.
- Raman de validat pe camera formatul raspunsurilor HTTP/status, compatibilitatea endpointului hangup, afisarea avariei `UNKNOWN` pe panou si efectul timeout-urilor W5500 asupra celorlalte socketuri.

## Decizii confirmate

- Fiecare cabina are o pereche panou-camera. Camera curenta, testata fizic, are IP-ul `192.168.2.180` si HTTP pe portul `80`.
- Pentru prima versiune, IP-ul camerei va fi configurat per panou in `Config.h`. Configurarea din Web UI poate fi adaugata ulterior, daca este necesara.
- Apel pasager: `POST /api/v1/sip/call`.
- Starea apelului: `GET /api/v1/sip/status`.
- Inchidere apel, daca fluxul o cere: `POST /api/v1/sip/hangup`; confirma compatibilitatea endpointului pe firmware-ul OpenIPC instalat inainte de a-l folosi.
- Raspunsul HTTP 200 la POST confirma acceptarea comenzii de catre camera, nu preluarea apelului.
- Mapare status confirmata fizic: `ringing:true` sau `state:"calling"` -> `SIP_RINGING`; `state:"confirmed"` -> `SIP_ANSWERED`; `idle:true` si `activeLegs:0` -> apel incheiat/inactiv.
- Apel-defect este declansat de panou pe baza lui `state.lift1.svc`; valoarea bruta `5` este decodata ca `ServiceState::Normal`, iar orice alta stare decodata este anormala.
- Starea anormala trebuie sa ramana continua pe durata unui debounce configurat in `Config.h` inainte de o singura declansare a apelului-defect. Revenirea la `Normal` reseteaza temporizatorul si rearmeaza detectia.
- Apel-defect foloseste scriptul local al camerei (`GET /cgi-bin/defect.cgi`) pentru a notifica Twilio. Nu comuta releul difuzorului si nu porneste ringback-ul slotului `04`.
- Nu se conecteaza buzzer. Slotul `04` este confirmat ca slot fix pentru ringback; fragmentul WAV scurt din slot se reda repetat cat timp starea este `SIP_RINGING` si redarea anterioara s-a terminat.
- Slotul `04` nu este reasignabil unei alte functii/reguli. Fisierul WAV din slot se poate incarca, inlocui sau sterge prin aceeasi procedura folosita pentru celelalte sloturi. Slotul `04` nu are copie audio hardcodata de rezerva.
- Nivelurile GP2 sunt confirmate: HIGH selecteaza difuzorul panoului, LOW selecteaza difuzorul camerei. Functionarea releului la pornire/reset a fost testata si este corecta. In regim normal, difuzorul este conectat la panou si trece pe camera numai in timpul convorbirii.
- Butonul de alarma/intercom este pe GP7, activ LOW.

## Secventa functionala

1. In repaus, prima apasare noua pe GP7 reda mesajul din slotul `01`.
2. Apasarile din timpul mesajului sunt ignorate. Dupa terminarea redarii incepe fereastra de 10 secunde.
3. A doua apasare distincta in aceasta fereastra cere camerei sa initieze apelul; rebondul GP7 este filtrat la 30 ms.
4. Cat timp se asteapta raspunsul tehnicianului, difuzorul comun ramane selectat pe panou. Cand statusul camerei este `SIP_RINGING`, panoul reda slotul `04`; cand fragmentul se termina si starea este in continuare `SIP_RINGING`, il cere din nou.
5. La `SIP_ANSWERED`, panoul opreste ringback-ul si comuta releul la camera pentru convorbire. Twilio continua sa fie singurul care colecteaza si valideaza DTMF `1`.
6. La incheiere, esec, expirarea timeout-ului sau resetare, panoul opreste orice ringback si revine la difuzorul panoului. Un raspuns invalid sau o eroare de retea nu se interpreteaza ca `SIP_IDLE`.
7. Daca fereastra de 10 secunde expira fara a doua apasare, secventa revine in repaus fara apel.
8. Dupa initierea apelului, orice noua apasare pe butonul de alarma este ignorata pe toata durata `SIP_RINGING` si `SIP_ANSWERED`; nu porneste un apel suplimentar si nu intrerupe apelul existent. Butonul se rearmeaza numai dupa terminarea, esecul sau timeout-ul apelului.

Ordinea releului de mai sus este necesara pentru a auzi slotul `04` in difuzorul comun: nu comuta difuzorul la camera inainte ca apelul sa fie raspuns. Aceasta inlocuieste secventa veche din `intercom_todo.md`, care a fost acum actualizat.

## Apel-defect

- Detectia apartine panoului si foloseste starea curenta `SharedPanel::lift1.svc`, nu statusul primit de la camera.
- In protocol, valoarea bruta `5` inseamna functionare normala si este decodata de firmware ca `ServiceState::Normal`. Logica de aplicatie compara enumul cu `ServiceState::Normal`, nu compara valoarea interna a enumului cu numarul `5`.
- `Fault`, `Revision`, `Missing` si orice alta valoare decodata diferita de `ServiceState::Normal` sunt anormale. Daca starea anormala persista continuu cel putin durata configurata in `Config.h`, panoul solicita o data apelul-defect prin `GET /cgi-bin/defect.cgi`.
- Temporizatorul porneste la prima observare a starii anormale, se reseteaza daca starea revine la `Normal` inainte de expirare si se rearmeaza dupa revenirea la `Normal` dupa o alerta declansata. O singura stare anormala continua nu trebuie sa genereze cereri repetate la fiecare ciclu de update.
- Durata debounce este o constanta hardcodata in `Config.h`; valoarea aleasa pentru testare este 10 s si trebuie validata pe teren.
- Apelul-defect nu comuta GP2/releul si nu reda slotul `04`; difuzorul ramane selectat pe panou.
- Raspunsul HTTP al scriptului camerei poate fi `200 OK` chiar cand rezultatul Twilio din corp indica `429`/cooldown. Clientul trebuie sa citeasca si sa interpreteze corpul conform formatului efectiv al scriptului, nu sa considere doar statusul HTTP drept confirmare a apelului.
- Apelul-defect este emis o singura data per episod anormal; retry-ul dupa o eroare HTTP/retea nu este activat.

## Pasi de implementare

### 0. Inchide deciziile hardware si de operare

- Foloseste nivelurile GP2 confirmate: HIGH pentru difuzorul panoului si LOW pentru difuzorul camerei. Configureaza HIGH ca stare sigura inainte de orice activitate audio sau de retea; comportamentul la boot/reset este deja testat si validat.
- Pastreaza asocierea fixa a ringback-ului la slotul `04`, independent de continutul WAV. Permite incarcarea, inlocuirea si stergerea WAV-ului prin fluxul normal de administrare a sloturilor, dar nu permite reasignarea slotului la o regula audio.
- Nu adauga fallback hardcodat pentru slotul `04`. Daca slotul este gol sau invalid si nu exista o sursa WAV recuperabila prin mecanismul normal al sloturilor, ringback-ul ramane mut pana cand slotul este reparat/incarcat din nou.
- Politica de pierdere status implementata: primele 4 poll-uri pastreaza ultima stare; dupa 5 esecuri consecutive starea devine `UNKNOWN`, ringback-ul se opreste, iar poll-ul continua la 1.5 s. Un status valid restabileste automat starea raportata.
- Timeout-ul absolut implementat este 200 s; expirarea inchide local apelul fara comanda hangup, deoarece endpointul nu este validat.
- Debounce-ul de apel-defect este 10 s; cererea se emite o singura data per episod anormal, fara retry automat dupa eroare.
- Pastreaza pentru fiecare panou IP-ul camerei si MAC-ul panoului unice; verifica rezervarile DHCP sau adresele statice din LAN.

### 1. Configurarea camerei

- Adauga in `Config.h` configuratia camerei pentru imaginea firmware a panoului: IP, port HTTP si timeout-uri.
- Constanta de debounce pentru apel-defect este 10 s si ramane hardcodata in `Config.h`, fara expunere in Web UI.
- Pentru panoul testat, valoarea initiala este `192.168.2.180:80`; nu copia aceeasi configuratie IP pentru alte cabine fara verificare.
- Nu adauga credentiale Twilio in firmware. Panoul apeleaza doar API-ul local al camerei.
- Pastreaza configurarea Web UI ca etapa ulterioara; daca se adauga, cere autentificare, valideaza octetii IP si persista setarea atomic.

### 2. Client HTTP pentru camera

- Integreaza un serviciu dedicat in bucla Core 0 existenta; foloseste `Ethernet_Generic` si infrastructura W5500 curenta, nu un `loop()` sau o initializare Ethernet separata.
- Implementeaza tranzitii de retea cu timeout-uri si lucru incremental, astfel incat conectarea, citirea raspunsului si poll-ul sa nu blocheze procesarea audio.
- Trimite `POST /api/v1/sip/call`; trateaza codul HTTP 200 doar ca acceptare a comenzii.
- Pentru toate endpointurile `/api/v1/*`, adauga `Authorization: Basic <base64(user:parola)>`; citeste tokenul Base64 din configuratia locala ignorata de Git, nu il hardcoda in fisierul sursa.
- Pentru apel-defect, trimite `GET /cgi-bin/defect.cgi` numai dupa expirarea debounce-ului. Citeste raspunsul complet si nu deduce rezultatul Twilio doar din codul HTTP exterior.
- Interogheaza periodic `GET /api/v1/sip/status` pe durata apelului. Perioada initiala propusa este 600 ms, apoi se valideaza pe hardware.
- Citeste raspunsul HTTP complet in limite de buffer si valideaza statusul, lungimea si campurile JSON necesare.
- Reprezinta explicit starea `UNKNOWN` pentru timeout, deconectare, raspuns HTTP invalid sau JSON incomplet. Nu transforma erorile in `SIP_IDLE`.
- Inchide fiecare conexiune in toate caile de succes si eroare. Nu pastra comenzi de apel expirate pentru retransmitere dupa reconectare.

### 3. Masina de stari pentru buton

- Pastreaza prima apasare existenta ca declansator al slotului `01`.
- Adauga stari explicite pentru redarea mesajului initial, asteptarea eliberarii butonului, fereastra de 10 secunde si asteptarea raspunsului SIP.
- Porneste apelul numai la a doua apasare noua dupa terminarea slotului `01`.
- Filtreaza rebondul de pe GP7 cu un debounce de 30 ms pentru apasare si eliberare.
- Ignora apasarile suplimentare in timpul mesajului initial si aplica politica stabilita pentru apasarile din timpul unui apel.
- Dupa initierea apelului, ignora apasarile butonului in `SIP_RINGING` si `SIP_ANSWERED`; rearmeaza butonul numai dupa iesirea din fluxul apelului.
- Pastreaza prioritatile existente pentru alarma, overload si regulile audio; defineste explicit cum acestea intrerup sau suspenda ringback-ul.
- Detecteaza defectul prin `state.lift1.svc != ServiceState::Normal`; porneste/resetaza temporizatorul la tranzitiile anormala/normala si emite o singura cerere dupa persistenta continua pe durata setata.
- Trateaza `ServiceState::Missing` ca anormal conform regulii „orice valoare diferita de normal”; la pornire, incepe temporizarea de la prima observare a starii, fara a presupune de cat timp exista.

### 4. Ringback si releu

- Pastreaza selectat difuzorul panoului pe durata `SIP_RINGING`, astfel incat slotul `04` sa fie audibil.
- Cere redarea slotului `04` o singura data la intrarea in `SIP_RINGING`, apoi din nou numai dupa ce `playbackIdle()` confirma terminarea fragmentului si camera raporteaza in continuare `SIP_RINGING`.
- Nu relansa slotul `04` in fiecare ciclu de poll si nu suprapune copii ale fragmentului.
- Foloseste administrarea si validarea WAV existente pentru slotul `04`: incarcare, inlocuire si stergere raman identice celorlalte sloturi; asocierea slotului cu ringback-ul ramane fixa. Nu adauga sunet hardcodat de rezerva; daca slotul nu poate reda un WAV valid, nu reda alt sunet.
- La `SIP_ANSWERED`, opreste imediat ringback-ul, apoi comuta GP2 la camera.
- La final, esec, timeout, stare necunoscuta peste pragul stabilit sau reboot, opreste ringback-ul si readuce GP2 la selectia sigura a panoului.
- Verifica ca cererea de oprire/relansare a slotului `04` nu intra in conflict cu mecanismul de redare si cu prioritatile din `EventEngine`.

### 5. Verificare incrementala

- Build PlatformIO pentru mediul `marble` dupa fiecare etapa de firmware.
- Test pe banc: initializare GP2, prima apasare, redarea slotului `01`, ignorarea apasarilor in timpul mesajului, fereastra de 10 secunde si a doua apasare distincta.
- Test HTTP cu camera: POST de apel acceptat/refuzat, status `calling`, `confirmed`, `idle`, raspuns invalid, camera offline si reconectare.
- Test buton in apel: apasari in `SIP_RINGING` si `SIP_ANSWERED` nu declanseaza apeluri suplimentare, nu opresc apelul si nu modifica selectia releului/ringback-ul; butonul functioneaza din nou dupa terminarea apelului.
- Test apel-defect: fiecare stare anormala declanseaza numai dupa durata completa; revenirea la normal inainte de expirare anuleaza temporizatorul; o stare anormala continua genereaza o singura cerere; revenirea la normal rearmeaza sistemul. Verifica si lipsa comutarii releului.
- Testeaza raspunsul scriptului pentru succes si cooldown `429` in corp, inclusiv cazul in care statusul HTTP exterior este `200`.
- Test audio/releu: slotul `04` se repeta fara suprapunere doar in `SIP_RINGING`; se opreste la `SIP_ANSWERED`; vocea camerei se aude dupa comutarea releului.
- Test Twilio: verificarea `digits === '1'` ramane in fluxul Twilio; confirmarea din panou nu trebuie sa porneasca, sa simuleze sau sa ocoleasca DTMF.
- Testeaza si apel fara raspuns, ocupat, hangup, expirarea timeout-ului, pierderea Ethernetului si reboot in fiecare stare relevanta.
- Test de regresie: redarea normala, sloturile de alarma/overload, regulile audio, Web UI, Ethernet si porturile deja folosite functioneaza neschimbat.
- Inainte de exploatare, verifica pe fiecare cabina IP-ul camerei, MAC-ul unic al panoului, selectia reala a releului la HIGH/LOW si secventa audio completa.

## Criterii de acceptare

- Prima apasare reda mesajul local; apelul incepe numai la a doua apasare valida in fereastra de 10 secunde de dupa mesaj.
- Slotul `04` este auzit prin difuzorul comun cat timp starea camerei este `SIP_RINGING`, fara buzzer si fara comutare prematura a releului.
- Slotul `04` se repeta secvential, nu se suprapune, si se opreste la `SIP_ANSWERED`.
- Apasarile noi ale butonului de alarma sunt ignorate cat timp apelul este in `SIP_RINGING` sau `SIP_ANSWERED` si butonul se rearmeaza dupa terminarea apelului.
- Difuzorul comuta la camera numai dupa raspunsul confirmat; la inchidere sau eroare revine la selectia sigura a panoului.
- Apelul-defect este declansat de starea ascensorului din panou dupa debounce-ul configurat, o singura data per episod anormal, fara comutarea difuzorului.
- Doar Twilio valideaza tasta `1`; niciun raspuns HTTP 200 nu este prezentat ca apel preluat.
- Erorile de retea/JSON raman `UNKNOWN`, nu sunt raportate fals ca apel incheiat si nu blocheaza Core 0.
- Functia ringback ramane asociata fix slotului `04`, dar WAV-ul poate fi incarcat, inlocuit sau sters prin procedura standard; slotul nu este reasignabil unei reguli audio si nu are fallback hardcodat.
- Toate testele fizice si de regresie de mai sus trec inainte de activarea pe cabine.