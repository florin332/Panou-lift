# Intercom auxiliar SIP / Twilio — TODO

## Scop și limite

- Vor fi echipate trei ascensoare cu hardware identic: panou RP2040 și cameră SSC30KQ (camera OpenIPC din configurația discutată).
- Intercomul este o funcție auxiliară asociată camerei; nu înlocuiește sistemul existent de alarmare sau altă funcție obligatorie a ascensorului.
- Comunicația intercomului este audio bidirecțională. Nu este necesar flux video prin Twilio.
- Apelurile intercom vor folosi SIP prin Twilio și un singur număr local comun celor trei ascensoare.
- Apelurile de la ascensoare vor fi prezentate tehnicienilor; fluxul de preluare și robotul vocal vor fi gestionate de Twilio.
- Implementarea firmware a început; cerințele actuale și stadiul complet sunt urmărite în `panou-openipc_todo.md`.

## Hardware confirmat

- GP7 este butonul fizic de alarmă/intercom; apăsarea este activă la LOW.
- Microfonul rămâne conectat permanent la camera SSC30KQ/OpenIPC și a fost testat funcțional.
- Panoul și camera folosesc același difuzor, selectat prin releu.
- GP2 (`Pins::Relay::SPEAKER_SELECT`) comandă releul: LOW selectează ieșirea audio a camerei.
- GP3 este liber; vechile intrări TX_DATA de pe GP2/GP3 și socketul TCP 2006 au fost eliminate.
- Nivelurile GP2 sunt confirmate: HIGH selectează difuzorul panoului, LOW selectează difuzorul camerei; inițializarea la boot folosește HIGH.

## Flux funcțional agreat

1. În repaus, o apăsare nouă pe GP7 pornește mesajul audio din slotul 1.
2. Apăsările produse cât timp mesajul se redă sunt ignorate.
3. După terminarea mesajului începe o fereastră de 10 secunde.
4. Apăsările suplimentare în timpul unui apel activ sunt ignorate.
5. Dacă a doua apăsare apare în fereastră, se solicită inițierea apelului SIP; difuzorul panoului rămâne selectat pe durata soneriei.
6. Dacă expiră cele 10 secunde fără a doua apăsare, secvența revine în repaus. Următoarea apăsare reia fluxul de la mesajul din slotul 1.
7. Microfonul nu se comută; rămâne permanent la camera SSC30KQ/OpenIPC.
8. La preluarea confirmată (`SIP_ANSWERED`), se oprește ringback-ul și GP2 trece LOW pentru convorbire. La terminarea apelului, difuzorul revine la panou prin GP2 HIGH.
9. Slotul `04` este rezervat ringback-ului; fragmentul WAV se repetă secvențial numai cât timp statusul este `SIP_RINGING`.

## Arhitectura de apel — SIP / Twilio

- Calea de apel convenită este SIP prin Twilio; numărul local Twilio este comun celor trei unități.
- La primirea apelului, Twilio redă tehnicienilor mesajul: „Apel de la ascensorul N, apăsați tasta 1 pentru preluare”.
- Tehnicianul care apasă tasta `1` preia apelul; gestionarea promptului, a introducerii DTMF și a preluării aparține Twilio.
- Twilio trebuie să primească identitatea ascensorului apelant pentru a completa corect `N` în mesajul vocal.
- Dacă există deja un apel activ, acesta continuă; apelantului celui de-al doilea ascensor Twilio îi transmite: „Așteptați, apel în curs”.
- Apelul secundar rămâne în așteptare; politica detaliată a cozii se va stabili ulterior.
- Pentru versiunea curentă, panoul cere camerei OpenIPC să inițieze apelul SIP prin API-ul HTTP local; integrarea audio SIP/Twilio rămâne de validat cap-coadă.
- RP2040/W5500 nu trebuie să stocheze credențialele Twilio; mecanismul de autentificare SIP și locația eventualului gateway rămân de stabilit.
- Trebuie definită legătura audio bidirecțională dintre SIP/Twilio și microfonul/ieșirea audio ale camerei SSC30KQ/OpenIPC.
- Firmware-ul citește starea prin `GET /api/v1/sip/status`; terminarea este acceptată numai cu `idle:true` și `activeLegs:0`.
- Pentru cele trei unități și numărul comun, trebuie definit cum ajunge ID-ul ascensorului în fluxul Twilio (de exemplu, identitate SIP, Caller ID sau metadate). Mecanismul nu este ales încă.
- Se dorește numai audio bidirecțional; nu este cerută transmiterea video către operator.

## Decizii rămase

- Echipamentul care acționează ca endpoint SIP/gateway și metoda prin care butonul de pe panou inițiază apelul.
- Transmiterea ID-ului ascensorului către fluxul Twilio pentru anunțul vocal.
- Politica detaliată a cozii pentru apelurile aflate în așteptare.
- Protocolul/codec-ul audio SIP suportat efectiv de camera SSC30KQ/OpenIPC și interconectarea lui cu Twilio.
- Compatibilitatea efectivă a endpointurilor de apel/status și a răspunsurilor lor pe versiunea instalată de OpenIPC.
- Comportamentul la apel fără răspuns, ocupat, eșec Twilio, pierderea rețelei sau pierderea alimentării; inclusiv timeout și eventual retry.
- Timeout-ul de 200 s și recuperarea statusului după cinci poll-uri eșuate trebuie validate pe hardware.

## Note de domeniu

- Conform precizării utilizatorului, ascensoarele vizate nu au în prezent intercom, iar această funcție este un add-on auxiliar asociat camerei de supraveghere, nu un înlocuitor pentru un sistem existent de alarmare.
- Cerințele inițiale sunt păstrate aici; implementarea firmware a început, iar secvența releu/ringback de mai sus înlocuiește ordinea veche.
