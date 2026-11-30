# Plan: Reguli Audio pe Evenimente

Acest document descrie implementarea propusă; funcționalitatea de reguli nu este încă implementată. Fiecare fază de mai jos se implementează și se testează fizic înainte de a începe faza următoare. Dacă un test fizic eșuează, se oprește progresul și se repară faza curentă. Configurarea regulilor se va face exclusiv din interfața web.

## Specificație

- Vor exista 10 reguli configurabile, fiecare asociind un trigger și un slot WAV `01`–`10`.
- O regulă poate conține cel mult 3 triggere. Fiecare trigger are propriul delay `0`–`120` secunde; `0` înseamnă fără întârziere.
- Pentru reguli cu mai multe triggere, operatorul AND/OR se selectează explicit; nu există operator implicit.
- AND memorează fiecare trigger până când toate triggerele și delay-urile lor s-au îndeplinit. Regula se anulează dacă stările/condițiile relevante devin invalide.
- OR declanșează regula la primul trigger al cărui delay expiră cu condițiile încă valide; redarea are loc o singură dată pentru acea activare.
- Triggerele duplicate între reguli sunt permise. Dacă mai multe reguli se declanșează împreună, WAV-urile se redau secvențial, în ordinea ID-ului regulii. După redare, regula se rearmează când triggerele implicate revin inactive.
- Triggere disponibile:
  1. Stop: direcția trece din Up/Down în Idle.
  2. Urcare: direcția trece din Idle în Up.
  3. Coborâre: direcția trece din Idle în Down.
  4. Ocupare: starea trece din Liber în Ocupat.
  5. Eliberare: starea trece din Ocupat în Liber.
  6. Poziție: ascensorul ajunge la etajul configurat `n`.
  7. Alarmă: apăsarea butonului de alarmă.
  8. Destinație: destinația trece la `n`.
  9. Overload: intrarea de suprasarcină devine activă.
- Pentru Poziție și Destinație, `n` este valoarea brută `0`–`17`; `0` este etajul afișat ca `P`. Aceste triggere sunt evenimente la tranziția în valoarea `n`, nu condiții repetate la fiecare ciclu.
- Valori implicite: regula 1 = Stop / slot 01; regula 2 = Overload / slot 02; regula 3 = Alarmă / slot 03. Regulile 4–10 pornesc dezactivate.
- Repetarea sunetului Overload are interval configurabil `0`–`120` secunde, implicit `5`; `0` dezactivează repetarea.
- La migrarea primei porniri cu noul format, ignoră vechea mapare `mb_99` și inițializează valorile implicite de mai sus.
- În funcționare normală, slotul este verificat după metadatele de integritate; logica evenimentelor nu caută și nu indexează fișiere. Panoul nu depinde de numele WAV din slot, ci de starea valid/invalid. Pentru slot invalid la Stop, Overload sau Alarmă, redă copia de avarie hardcodată.
- `mb_83 x` identifică fișierul SD după prefixul numeric din nume. `mb_84 nn` redă direct slotul LittleFS `nn`, indiferent de numele original al fișierului asociat.
- În interfața web, redarea directă SD/LittleFS este disponibilă după autentificare, fără intrare în Service Mode. Etichetele controalelor folosesc numele original și se actualizează după upload/alocare; apăsarea Play nu declanșează indexare.

## Procedura Upload WAV

1. **Upload PC → SD și validare:** în zona web autentificată, cu Service Mode activ, transferă fișierul pe SD și validează formatul și CRC-ul pe panou. Păstrează regulile validate ale uploadului existent pentru nume și format WAV. Nu copia automat fișierul în LittleFS.
2. **Alocare manuală SD → slot LittleFS:** în zona Service, indexează fișierele SD cât timp LCD-ul este înghețat și afișează numele complet. Operatorul selectează fișierul după nume și slotul de destinație `01`–`10`; copiază fișierul în slot și verifică integritatea copiei înainte de a-l declara valid.
3. Păstrează numele original ca metadată asociată slotului, împreună cu rezultatul verificării integrității. LittleFS poate păstra fișierul fizic ca `NN.wav`; numele original este pentru afișare și selecție, nu pentru redarea evenimentului.
4. Actualizează etichetele de redare SD după upload și etichetele sloturilor LittleFS după alocare. La redare folosește ID-ul SD sau slotul cunoscut, fără scanare/indexare.
5. Orice indexare/reindexare SD/LittleFS, inclusiv indexarea necesară la pornire, și orice operație administrativă de upload/alocare/copiere/validare se face numai după înghețarea LCD-ului și confirmarea că randarea Core 1 este oprită. Redarea unui fișier SD identificat sau a unui slot LittleFS cunoscut este separată: nu indexează și nu caută fișiere, și trebuie să rămână neblocantă pentru afișaj.

## Pași de Implementare

1. **Eliminare `mb_99`:** elimină comanda din parser, tipurile și dispatch-ul `ServiceMenu`, whitelist-ul web și documentația serială; elimină logica de mapare persistentă specifică lui dacă nu mai are alt consumator. Nu schimba încă procedura WAV sau motorul de reguli. Păstrează `mb_83` și `mb_84` ca redări directe.
  - **Stare:** implementat (comanda, handler-ul, whitelist-ul web și setterii de mapare eliminați; enum-ul `AudioEvent` și default-urile Stop/01, Alarmă/02, Overload/03 păstrate). Așteaptă testul fizic.
  - **Test fizic obligatoriu:** build și probă pe panou pentru pornire, meniu service, comenzi seriale/web permise și sunetele existente. Confirmă că `mb_99` este respinsă și că LCD-ul, service menu și redarea nu se blochează. Nu începe pasul 2 până când testul trece.
2. **Upload WAV în doi pași:** separă uploadul PC→SD de alocarea SD→LittleFS. Primul pas validează fișierul pe SD și nu îl copiază automat în FS. Al doilea pas indexează SD cu LCD înghețat, permite alegerea explicită după numele fișierului și slotului `01`–`10`, copiază și validează slotul, apoi actualizează metadatele și etichetele din interfață. Adaptează redarea directă web `mb_83`/`mb_84` pentru acces autentificat fără Service Mode; redarea nu indexează.
  - **Test fizic obligatoriu:** testează separat upload valid/invalid PC→SD, indexare cu ecran înghețat, alocare la un slot diferit de prefixul fișierului, verificarea CRC după copiere, redare SD după ID, redare FS după slot, etichete și comportamentul la fișier/slot invalid. Verifică revenirea LCD-ului și absența blocajelor Core 1 înainte de pasul 3.
3. **Persistența regulilor:** definește formatul pentru 10 reguli, maximum 3 triggere/regulă, operator AND/OR, slot și parametri. Adaugă versiune, CRC, limite și salvare atomică fără coliziuni cu zonele EEPROM existente. Ignoră vechea mapare `mb_99`; inițializează Stop/01, Overload/02, Alarmă/03, iar regulile 4–10 dezactivate.
  - **Test fizic obligatoriu:** salvează, repornește și verifică toate valorile, inclusiv migrarea, CRC invalid și recuperarea la valorile implicite; verifică LCD-ul și meniul service.
4. **Motorul de evenimente:** separă detecția tranzițiilor de redare; implementează triggerele, întârzierile fără blocare, AND/OR, anulare, rearmare, duplicate și ordinea de execuție după ID-ul regulii. Redarea folosește sloturile validate fără indexare. Pentru cele trei sunete principale, folosește fallback-ul hardcodat dacă slotul nu este valid.
  - **Test fizic obligatoriu:** probează individual toate triggerele și tranzițiile, delay 0 și nenul, condiții anulate, AND/OR, reguli duplicate, coadă și secvențiere; verifică fallback-urile și lipsa blocajelor LCD/Core 1.
5. **Editorul web și sesiunea de configurare:** adaugă editarea celor 10 reguli exclusiv în web. Schimbările rămân temporare până la „Finalizează”; salvează lotul complet numai atunci. La „Setări reguli”, îngheață LCD-ul și afișează „Sound settings in progress” înaintea oricărei indexări/operații FS/SD. Aplică timeout de inactivitate de 2 minute; la expirare abandonează schimbările nesalvate și revine la live.
  - **Test fizic obligatoriu:** verifică autentificarea, intrarea/ieșirea, finalizează, abandon, timeout, refresh/pierderea sesiunii și operațiile de indexare; confirmă că LCD-ul revine corect și nu apar blocaje.
6. **Repetarea Overload:** adaugă intervalul configurabil `0`–`120` secunde, implicit `5`; `0` dezactivează repetarea.
  - **Test fizic obligatoriu:** testează dezactivat, interval minim și interval reprezentativ, inclusiv anulare la dispariția overload și interacțiunea cu celelalte sunete.
7. **Regresie finală:** verifică integritatea la pornire și redare, slot lipsă/corupt, upload întrerupt, copiere eșuată, SD/LittleFS indisponibil, acces concurent și revenirea din orice stare de configurare la afișarea live.
  - **Test fizic obligatoriu:** rulează scenariile complete pe panou; încheie numai după confirmarea că LCD-ul, Service Mode, redarea directă și toate evenimentele funcționează fără blocaje.

## Criterii de Acceptare

- Fiecare fază are test fizic trecut înainte să înceapă faza următoare.
- Uploadul PC→SD și alocarea SD→LittleFS sunt operații separate; niciun upload nu alocă automat un slot FS.
- Indexarea/reindexarea SD/LittleFS, inclusiv la pornire, și operațiile administrative de upload/alocare/copiere/validare se execută numai cu LCD-ul înghețat; redarea normală nu indexează și nu depinde de numele WAV.
- Sloturile LittleFS păstrează integritatea verificată și metadatele numelui original necesare interfeței.
- Regulile și intervalul Overload supraviețuiesc repornirii și sunt validate prin CRC.
- Nicio regulă nu este aplicată parțial: toate schimbările din sesiunea web se salvează împreună sau sunt abandonate.
- Configurarea web nu face acces FS/SD în timp ce LCD-ul continuă actualizarea live.
- Redarea triggerelor nu blochează bucla și păstrează ordinea deterministă a regulilor.
- `mb_99` nu mai este acceptată; `mb_83 x` redă după ID-ul prefixului de pe SD, iar `mb_84 nn` redă direct slotul `nn`, independent de numele fișierului. În web, ambele sunt disponibile după autentificare, fără Service Mode.
