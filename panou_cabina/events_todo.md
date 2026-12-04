# Plan: Reguli Audio pe Evenimente

Acest document descrie implementarea propusă; funcționalitatea de reguli nu este încă implementată. Fiecare fază de mai jos se implementează și se testează fizic înainte de a începe faza următoare. Dacă un test fizic eșuează, se oprește progresul și se repară faza curentă. Configurarea regulilor se va face exclusiv din interfața web.

## Specificație

- Evenimente fixe, neconfigurabile, declanșate numai hardware (pentru ele se poate schimba doar sunetul din slot):
  - **Alarmă** → slot `01`: apăsarea butonului (persoană blocată în cabină) are prioritate generală, oprește orice sunet în curs, golește coada și inițiază legătura prin intercom; cât timp alarma este activă, lanțul audio rămâne liber (nu se redă nimic altceva). Condiția de dezactivare se stabilește ulterior.
  - **Overload** → slot `02`: întrerupe sunetele regulilor și golește coada; nu poate apărea în practică peste alarmă. Repetarea are interval configurabil `0`–`120` secunde, implicit `5`; `0` dezactivează repetarea.
- Ordinea de prioritate: Alarmă → Overload → Stop pur → alte evenimente.
- Vor exista 10 reguli configurabile, fiecare asociind triggere și un slot WAV `03`–`10` (sloturile `01`/`02` sunt rezervate Alarmă/Overload).
- O regulă poate conține cel mult 3 triggere. Fiecare trigger are propriul delay `0`–`120` secunde; `0` înseamnă fără întârziere.
- Pentru reguli cu mai multe triggere, operatorul AND/OR se selectează explicit; nu există operator implicit.
- AND memorează fiecare trigger până când toate triggerele și delay-urile lor s-au îndeplinit. Regula se anulează dacă stările/condițiile relevante devin invalide.
- OR declanșează regula la primul trigger al cărui delay expiră cu condițiile încă valide; redarea are loc o singură dată pentru acea activare.
- Triggerele duplicate între reguli sunt permise. Dacă mai multe reguli se declanșează împreună (în afara Alarmei și Overload), WAV-urile rămân în coadă și se redau secvențial, în ordinea ID-ului regulii. După redare, regula se rearmează când triggerele implicate revin inactive.
- Triggere disponibile în reguli:
  1. Stop: direcția trece din Up/Down în Idle.
  2. Urcare: direcția trece din Idle în Up.
  3. Coborâre: direcția trece din Idle în Down.
  4. Ocupare: starea trece din Liber în Ocupat.
  5. Eliberare: starea trece din Ocupat în Liber.
  6. Poziție: ascensorul ajunge la etajul configurat `n`.
  7. Destinație: destinația trece la `n`.
- Pentru Poziție și Destinație, `n` este valoarea brută `0`–`17`; `0` este etajul afișat ca `P`. Aceste triggere sunt evenimente la tranziția în valoarea `n`, nu condiții repetate la fiecare ciclu.
- „Stop pur” = regulă cu un singur trigger Stop; are fallback hardcodat (clipul de oprire).
- Valori implicite: regula 1 = Stop pur / slot `03`; regulile 2–10 pornesc dezactivate.
- La migrarea primei porniri cu noul format, ignoră vechea mapare `mb_99` și inițializează valorile implicite de mai sus.
- În funcționare normală, slotul este verificat după metadatele de integritate; logica evenimentelor nu caută și nu indexează fișiere. Panoul nu depinde de numele WAV din slot, ci de starea valid/invalid.
- Lanțul de redare la eveniment: slotul LittleFS (dacă ultima verificare a fost OK) → fișierul sursă de pe SD, identificat după numele salvat în `slots.dat` și validat față de manifest → copia de avarie hardcodată (numai Alarmă, Overload și Stop pur) → liniște, cu eroarea raportată. Pasul SD este provizoriu (vezi nota de la S3b) și poate fi eliminat cu revenire direct la copia hardcodată.
- `mb_83 x` identifică fișierul SD după prefixul numeric din nume (`01`–`31`). Redarea `mb_83 nn` este disponibilă numai pe serial USB, în Service Mode; interogarea `mb_83` rămâne și în pagina web de gestionare. `mb_84 nn` redă direct slotul LittleFS `nn` (`01`–`10`) și este liberă (serial + web după autentificare), indiferent de numele original al fișierului asociat.
- În interfața web, redarea directă este disponibilă după autentificare numai pentru sloturile LittleFS; redarea SD rămâne pe serial, în Service Mode. Etichetele cu numele fișierelor se adaugă ulterior; apăsarea Play nu declanșează indexare.

## Procedura Upload WAV

Cardul SD este montat intern; fișierele ajung pe card numai prin browser. Uploadul se face strict în 2 pași:

1. **Upload PC → SD:** fișierul `NN_nume.wav` (ID `01`–`31`, ASCII lowercase, cifre, `_`, `-`, maximum 31 de caractere) este validat (format + CRC32 calculat în browser) și scris doar pe SD. CRC-ul verificat este trecut de firmware în manifestul `/SOUNDS.CRC` (o linie `crc32hex nume`); liniile duplicatelor de ID șterse se elimină. Nu se atinge niciun slot.
2. **Încarcă în slot:** din lista fișierelor SD, orice fișier poate fi încărcat în orice slot `01`–`10`, indiferent de ID-ul său de pe SD. Operația se face per fișier, cere autentificare și Service Mode, iar fișierul trebuie să aibă linie în manifest și CRC identic; altfel este refuzat. Slotul vechi este șters înainte de copiere; dacă copierea eșuează, slotul rămâne gol. După copiere se recitește copia din LittleFS și se compară cu CRC-ul de referință, apoi se scrie intrarea slotului în `slots.dat` (CRC de referință + numele fișierului sursă).

Ambele operații se fac numai după înghețarea LCD-ului și confirmarea că randarea Core 1 este oprită. Indexarea SD se face la boot sau la intrarea în pagina de gestionare, tot cu display înghețat. Uploadul se va muta în pagina de gestionare sunete când aceasta capătă conținut.

## Integritatea sloturilor

- Există 10 sloturi LittleFS (`01.wav`–`10.wav`); fișierele `11.wav`–`31.wav` rămase din versiuni vechi se șterg la boot.
- `slots.dat` (LittleFS) păstrează pentru fiecare slot CRC-ul de referință și numele fișierului sursă de pe SD. Un slot este valid numai dacă CRC-ul calculat coincide cu referința. Sloturile existente fără intrare în `slots.dat` sunt invalide până la reîncărcare.
- Verificarea se face la boot și la fiecare tranziție Liber → Ocupat, numai pentru sloturile mapate pe evenimente/reguli. Verificarea rulează incremental pe Core 1, pe blocuri, și se suspendă cât timp există o cerere de redare; nu întârzie niciodată un eveniment.
- Când un slot e găsit corupt, se validează imediat și sursa de pe SD față de manifest; starea slotului devine: OK / corupt cu sursă SD validă / corupt fără sursă.
- Raportare: pe LCD apare „S !” cu caractere mici, galbene, plasat astfel încât să nu interfereze cu indicațiile ecranului; pagina web detaliază slotul defect.
- Repararea automată a unui slot corupt din sursa SD se implementează ulterior.

### Pași sloturi

S1. **10 sloturi:** `SLOT_COUNT = 10` în firmware, comenzi și web; ștergerea `11.wav`–`31.wav` la boot. ID-urile SD rămân `01`–`31`.
  - **Stare:** implementat. Copierea automată temporară la upload a fost eliminată la S4. Test fizic trecut.
S2. **`slots.dat` + verificare la boot** față de CRC-ul de referință; sloturile fără intrare devin invalide.
  - **Stare:** implementat — `slots.dat` (magic, versiune, 10 înregistrări `used/crc32/source[32]`, CRC32 propriu), scriere atomică prin `slots.tmp` + rename. Înregistrarea se șterge înaintea suprascrierii slotului și se scrie după read-back reușit. Test fizic trecut.
S3a. **Fallback hardcodat + indicator:** lanțul slot → hardcodat → liniște; cererea de redare păstrează evenimentul (`slot | event << 8`), iar Core 1 cere fallback-ul către Core 0 (`updateFallback()`). Indicatorul „S !” (universalis12, galben) în colțul dreapta-jos apare când un slot mapat pe un eveniment este invalid.
  - **Stare:** implementat. `AUDIO_EVENTS_VERSION` = 2 resetează maparea veche `mb_99` la Stop/01, Alarmă/02, Overload/03; `SLOTS_VERSION` = 2 a invalidat sloturile pentru test. Test fizic trecut.
S3b. **Pasul SD în lanț** (slot → SD după numele din `slots.dat`, validat față de manifest → hardcodat); se face după S5.
  - **Stare:** implementat — sursa SD a sloturilor mapate invalide se verifică incremental pe Core 1 (CRC = referința din `slots.dat`, preluată din manifest) la boot, după upload/încărcare/golire și când S5 găsește un slot corupt; la eveniment, slot invalid + sursă validă → `SDCard::playAudioPath()`, altfel hardcodat. Web: „Corupt (redare de pe SD)” / „Corupt (sursa SD invalida)”. Test fizic trecut.
  - **Notă:** redarea de pe SD în exploatare (SPI0 partajat cu LCD-ul) este acceptată ca pas de avarie, deoarece nu a produs probleme până acum. Dacă apar întreruperi audio sau artefacte LCD, pasul SD se elimină din lanț și slotul invalid trece direct la fallback-ul hardcodat (lanțul S3a).
S4. **Manifest `/SOUNDS.CRC` + upload strict în 2 pași:** uploadul scrie numai pe SD și actualizează manifestul; endpoint și interfață „Încarcă în slot” (fișier SD → slot ales, Service Mode); starea sloturilor în web.
  - **Stare:** implementat — copierea automată la upload eliminată; manifest rescris prin `/SOUNDS.TMP` (o singură linie per ID); endpoint-uri `POST /api/audio/slots` (`LIST`), `/api/audio/toslot` (`NN nume.wav`), `/api/audio/clearslot` (`NN`), ultimele două cu Service Mode; tabel sloturi (stare, sursă, CRC, eveniment mapat, „Golește”) și selector slot + „Incarca” în lista SD. Test fizic trecut.
S5. **Verificarea incrementală la Liber → Ocupat** pe Core 1, numai pentru sloturile mapate.
  - **Stare:** implementat — declanșare din `AlarmService` (`requestMappedSlotCheck()`), CRC pe blocuri de 512 B în `updateCore1()`, suspendată la orice cerere de redare (slotul se reia), fișierul se închide în `acknowledgeDisplay()` înaintea scrierilor Core 0 în LittleFS. Hook de test `TEST_FAIL_CHECK_SLOT` (trebuie 0). Test fizic trecut.
  - **Stare:** implementat — `AlarmService` detectează tranziția și cere `requestMappedSlotCheck()`; Core 1 recalculează CRC-ul sloturilor mapate valide câte un bloc de 512 B pe iterație și îl compară cu `slots.dat`. Verificarea cedează oricărei cereri de redare (slotul curent se reia de la început) și se oprește înaintea oricărei operații LittleFS de pe Core 0 (fișierul se închide în `acknowledgeDisplay()`). Slotul cu CRC diferit devine invalid → „S !” și fallback. Pentru test, `TEST_FAIL_CHECK_SLOT` forțează eșecul unui slot; trebuie să rămână 0. Așteaptă testul fizic.
S6. **Reparare automată** (ulterior).

## Pași de Implementare

1. **Eliminare `mb_99`:** elimină comanda din parser, tipurile și dispatch-ul `ServiceMenu`, whitelist-ul web și documentația serială; elimină logica de mapare persistentă specifică lui dacă nu mai are alt consumator. Nu schimba încă procedura WAV sau motorul de reguli. Păstrează `mb_83` și `mb_84` ca redări directe.
  - **Stare:** implementat (comanda, handler-ul, whitelist-ul web și setterii de mapare eliminați; enum-ul `AudioEvent` și default-urile Stop/01, Alarmă/02, Overload/03 păstrate). Așteaptă testul fizic.
  - **Test fizic obligatoriu:** build și probă pe panou pentru pornire, meniu service, comenzi seriale/web permise și sunetele existente. Confirmă că `mb_99` este respinsă și că LCD-ul, service menu și redarea nu se blochează. Nu începe pasul 2 până când testul trece.
2. **Acces redare și pagina de gestionare sunete:** `mb_84 nn` devine liberă (serial + web, fără Service Mode). Redarea de pe SD (`mb_83 nn`) rămâne numai pe serial USB, în Service Mode. Pagina principală web primește butoane simple de redare a sloturilor și butonul „Gestionare sunete”: la apăsare se îngheață întâi display-ul cu mesajul „UPDATE SOUNDS”, apoi se deschide pagina de gestionare; butonul „Back” dezgheață display-ul și revine. Pagina de gestionare este deocamdată oarbă (doar Back); ulterior va găzdui uploadul WAV, lista fișierelor SD, „Încarcă în slot” și indexarea la intrarea în pagină. Uploadul trece la 2 pași conform secțiunii „Pași sloturi”.
  - **Stare:** implementat parțial — `mb_84` liberă peste tot, `mb_83 nn` mutată pe serial cu Service Mode, butoane de redare slot 01–10 în web după autentificare, pagina oarbă cu înghețare/dezghețare display. Așteaptă testul fizic.
  - **Test fizic obligatoriu:** build și probă: redare slot din web fără Service Mode, `mb_84` pe serial cu și fără Service Mode, `mb_83 nn` respinsă în afara Service Mode, intrarea în pagina de gestionare îngheață LCD-ul cu „UPDATE SOUNDS”, Back revine la live, iar meniul service, uploadul și redarea evenimentelor nu se blochează. Nu începe pasul 3 până când testul trece.
3. **Persistența regulilor:** definește formatul pentru 10 reguli, maximum 3 triggere/regulă, operator AND/OR, slot și parametri. Adaugă versiune, CRC, limite și salvare atomică fără coliziuni cu zonele EEPROM existente. Ignoră vechea mapare `mb_99`; inițializează Stop/01, Overload/02, Alarmă/03, iar regulile 4–10 dezactivate.
  - **Stare:** implementat — `EventRules` (`rules.dat` în LittleFS: magic, versiune, dimensiune, CRC32; scriere atomică `rules.tmp` + rename), validare completă (slot 01–10, 1–3 triggere, operator obligatoriu And/Or pentru 2–3 triggere, etaj 0–17 numai la Poziție/Destinație, delay și repetare Overload 0–120 s). Maparea veche din EEPROM (octeții 16–27) eliminată. Până la motorul de la pasul 4, Stop/Alarmă/Overload folosesc slotul primei reguli active care conține triggerul; eveniment fără regulă = fără sunet. Citire JSON: `POST /api/audio/rules` (`LIST`). Hook de test `TEST_RULES_MODE` (trebuie 0). Test fizic trecut.
  - **Revizie v2:** Alarmă/Overload scoase din reguli (sloturi fixe 01/02, `slotForEvent` le returnează direct), regulile acceptă numai sloturile 03–10 și cele 7 triggere; implicit regula 1 = Stop pur / 03, regulile 2–10 dezactivate; `RULES_VERSION` = 2 (rules.dat v1 → valori implicite). Stop folosește temporar prima regulă activă „Stop pur”. Alarma activă = intrarea ALARM activă + durata sunetului (provizoriu, până la intercom); Stop pur întrerupe sunetul altei reguli (implementare la pasul 4). Test fizic trecut.
  - **Test fizic obligatoriu:** salvează, repornește și verifică toate valorile, inclusiv migrarea, CRC invalid și recuperarea la valorile implicite; verifică LCD-ul și meniul service.
4. **Motorul de evenimente:** separă detecția tranzițiilor de redare; implementează triggerele, întârzierile fără blocare, AND/OR, anulare, rearmare, duplicate și ordinea de execuție după ID-ul regulii. Redarea folosește sloturile validate fără indexare și lanțul de fallback din secțiunea „Integritatea sloturilor” (pasul S3).
  - **Stare:** implementat — `EventEngine` (Core 0, apelat din `AlarmService::update`): triggere Armed → Pending (delay fără blocare) → Satisfied, AND cu anulare la condiție invalidă, OR la primul trigger, rearmare când triggerele care au declanșat devin inactive; coadă prioritară Stop pur + coadă normală după ID. Alarma (slot 01) întrerupe tot, golește coada și blochează lanțul cât timp intrarea e activă + durata sunetului; Overload (slot 02) întrerupe regulile, golește coada, repetă după `overloadRepeatSeconds`; cât timp Overload e activ regulile sunt blocate. Stop pur întrerupe sunetul altei reguli. Redare prin `requestPlay(slot, fallback, interrupt)` cu token/cutoff pentru întreruperi sigure între nuclee; fallback hardcodat numai Alarmă/Overload/Stop pur; verificarea S5 și „S !” acoperă sloturile 01, 02 și ale regulilor active. Test fizic trecut.
  - **Stare:** implementat — `EventEngine` (Core 0, apelat din `AlarmService::update`): tranziții pentru cele 7 triggere, stări Armed/Pending/Satisfied cu delay nonblocant, AND (anulare completă la condiție invalidă) / OR, rearmare când triggerele care au declanșat devin inactive, coadă pe biți în ordinea ID-ului. Alarmă (slot 01): întrerupe tot, golește coada, blochează lanțul cât timp intrarea e activă + durata sunetului. Overload (slot 02): întrerupe regulile, golește coada, repetare din `rules.dat`; cât timp intrarea e activă regulile nu se declanșează. Stop pur întrerupe sunetul altei reguli. Întreruperea folosește tokenuri de cerere (`requestPlay(..., interrupt)`, `sCutoffToken`); stream-urile pornite după întrerupere sunt oprite de Core 0. Verificarea S5 și „S !” acoperă sloturile tuturor regulilor active + 01/02. Așteaptă testul fizic.
  - **Test fizic obligatoriu:** probează individual toate triggerele și tranzițiile, delay 0 și nenul, condiții anulate, AND/OR, reguli duplicate, coadă și secvențiere; verifică fallback-urile și lipsa blocajelor LCD/Core 1.
5. **Editorul web și sesiunea de configurare:** adaugă editarea celor 10 reguli exclusiv în web. Schimbările rămân temporare până la „Finalizează”; salvează lotul complet numai atunci. La „Setări reguli”, îngheață LCD-ul și afișează „Sound settings in progress” înaintea oricărei indexări/operații FS/SD. Aplică timeout de inactivitate de 2 minute; la expirare abandonează schimbările nesalvate și revine la live.
  - **Test fizic obligatoriu:** verifică autentificarea, intrarea/ieșirea, finalizează, abandon, timeout, refresh/pierderea sesiunii și operațiile de indexare; confirmă că LCD-ul revine corect și nu apar blocaje.
6. **Repetarea Overload:** adaugă intervalul configurabil `0`–`120` secunde, implicit `5`; `0` dezactivează repetarea.
  - **Test fizic obligatoriu:** testează dezactivat, interval minim și interval reprezentativ, inclusiv anulare la dispariția overload și interacțiunea cu celelalte sunete.
7. **Regresie finală:** verifică integritatea la pornire și redare, slot lipsă/corupt, upload întrerupt, copiere eșuată, SD/LittleFS indisponibil, acces concurent și revenirea din orice stare de configurare la afișarea live.
  - **Test fizic obligatoriu:** rulează scenariile complete pe panou; încheie numai după confirmarea că LCD-ul, Service Mode, redarea directă și toate evenimentele funcționează fără blocaje.

## Criterii de Acceptare

- Fiecare fază are test fizic trecut înainte să înceapă faza următoare.
- Uploadul WAV se face strict în 2 pași: upload PC → SD (cu manifest CRC), apoi „Încarcă în slot” în orice slot `01`–`10`, indiferent de ID-ul de pe SD; redarea nu indexează și nu depinde de numele WAV.
- Un slot este valid numai cu CRC identic celui de referință din `slots.dat`; slotul corupt se semnalează cu „S !” pe LCD și detaliat în web, iar evenimentul folosește lanțul de fallback.
- Indexarea SD se face la boot sau la intrarea în pagina de gestionare, iar uploadul și indexarea rulează numai cu LCD-ul înghețat; pagina de gestionare îngheață display-ul cu „UPDATE SOUNDS” la intrare și îl dezgheață la Back.
- Sloturile LittleFS păstrează integritatea verificată; numele fișierului sursă al fiecărui slot provine din `slots.dat`.
- Regulile și intervalul Overload supraviețuiesc repornirii și sunt validate prin CRC.
- Nicio regulă nu este aplicată parțial: toate schimbările din sesiunea web se salvează împreună sau sunt abandonate.
- Configurarea web nu face acces FS/SD în timp ce LCD-ul continuă actualizarea live.
- Redarea triggerelor nu blochează bucla și păstrează ordinea deterministă a regulilor.
- `mb_99` nu mai este acceptată; `mb_83 nn` redă de pe SD numai pe serial, în Service Mode; `mb_84 nn` redă direct slotul `nn` și este liberă (serial + web după autentificare).
