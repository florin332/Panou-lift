# Intercom auxiliar SIP / Twilio — TODO

## Scop și limite

- Vor fi echipate trei ascensoare cu hardware identic: panou RP2040 și cameră SSC30KQ (camera OpenIPC din configurația discutată).
- Intercomul este o funcție auxiliară asociată camerei; nu înlocuiește sistemul existent de alarmare sau altă funcție obligatorie a ascensorului.
- Comunicația intercomului este audio bidirecțională. Nu este necesar flux video prin Twilio.
- Apelurile intercom vor folosi SIP prin Twilio și un singur număr local comun celor trei ascensoare.
- Apelurile de la ascensoare vor fi prezentate tehnicienilor; fluxul de preluare și robotul vocal vor fi gestionate de Twilio.
- Logica intercomului nu a fost încă implementată în firmware. Acest document sintetizează cerințele și aspectele de clarificat.

## Hardware confirmat

- GP7 este butonul fizic de alarmă/intercom; apăsarea este activă la LOW.
- Microfonul rămâne conectat permanent la camera SSC30KQ/OpenIPC și a fost testat funcțional.
- Panoul și camera folosesc același difuzor, selectat prin releu.
- GP2 (`Pins::Relay::SPEAKER_SELECT`) comandă releul: LOW selectează ieșirea audio a camerei.
- GP3 este liber; vechile intrări TX_DATA de pe GP2/GP3 și socketul TCP 2006 au fost eliminate.
- Nivelul GP2 pentru selectarea difuzorului panoului trebuie confirmat la nivelul circuitului releului; se presupune HIGH, complementar cu LOW pentru cameră.

## Flux funcțional agreat

1. În repaus, o apăsare nouă pe GP7 pornește mesajul audio din slotul 1.
2. Apăsările produse cât timp mesajul se redă sunt ignorate.
3. După terminarea mesajului începe o fereastră de 10 secunde.
4. A doua apăsare trebuie să fie o apăsare nouă, cu eliberarea butonului între prima și a doua apăsare.
5. Dacă a doua apăsare apare în fereastră, GP2 trece LOW pentru a comuta difuzorul pe cameră și se solicită inițierea apelului SIP prin Twilio.
6. Dacă expiră cele 10 secunde fără a doua apăsare, secvența revine în repaus. Următoarea apăsare reia fluxul de la mesajul din slotul 1.
7. Microfonul nu se comută; rămâne permanent la camera SSC30KQ/OpenIPC.
8. La terminarea apelului, difuzorul trebuie comutat înapoi la panou. Comportamentul așteptat este GP2 HIGH, sub rezerva confirmării nivelului electric și a semnalului de închidere primit de firmware.

## Arhitectura de apel — SIP / Twilio

- Calea de apel convenită este SIP prin Twilio; numărul local Twilio este comun celor trei unități.
- La primirea apelului, Twilio redă tehnicienilor mesajul: „Apel de la ascensorul N, apăsați tasta 1 pentru preluare”.
- Tehnicianul care apasă tasta `1` preia apelul; gestionarea promptului, a introducerii DTMF și a preluării aparține Twilio.
- Twilio trebuie să primească identitatea ascensorului apelant pentru a completa corect `N` în mesajul vocal.
- Dacă există deja un apel activ, acesta continuă; apelantului celui de-al doilea ascensor Twilio îi transmite: „Așteptați, apel în curs”.
- Apelul secundar rămâne în așteptare; politica detaliată a cozii se va stabili ulterior.
- Trebuie stabilit ce echipament inițiază/gestionează sesiunea SIP (camera, un gateway local sau un serviciu cloud) și cum semnalizează panoul cererea de apel.
- RP2040/W5500 nu trebuie să stocheze credențialele Twilio; mecanismul de autentificare SIP și locația eventualului gateway rămân de stabilit.
- Trebuie definită legătura audio bidirecțională dintre SIP/Twilio și microfonul/ieșirea audio ale camerei SSC30KQ/OpenIPC.
- Închiderea apelului trebuie să determine revenirea releului la difuzorul panoului; trebuie definit cum ajunge starea de apel încheiat la panou.
- Pentru cele trei unități și numărul comun, trebuie definit cum ajunge ID-ul ascensorului în fluxul Twilio (de exemplu, identitate SIP, Caller ID sau metadate). Mecanismul nu este ales încă.
- Se dorește numai audio bidirecțional; nu este cerută transmiterea video către operator.

## Decizii rămase

- Echipamentul care acționează ca endpoint SIP/gateway și metoda prin care butonul de pe panou inițiază apelul.
- Transmiterea ID-ului ascensorului către fluxul Twilio pentru anunțul vocal.
- Politica detaliată a cozii pentru apelurile aflate în așteptare.
- Protocolul/codec-ul audio SIP suportat efectiv de camera SSC30KQ/OpenIPC și interconectarea lui cu Twilio.
- Cum este transmisă starea de apel încheiat către panou pentru revenirea releului.
- Confirmarea nivelului GP2 care selectează difuzorul panoului și starea releului la pornire/reset.
- Comportamentul la apel fără răspuns, ocupat, eșec Twilio, pierderea rețelei sau pierderea alimentării; inclusiv timeout și eventual retry.
- Confirmarea că a doua apăsare rămâne permisă numai după ce mesajul s-a terminat și în fereastra de 10 secunde; această regulă este înțeleasă ca cerință curentă.
- Comportamentul butonului în timpul unui apel activ: ignorare, închidere sau apel repetat.

## Note de domeniu

- Conform precizării utilizatorului, ascensoarele vizate nu au în prezent intercom, iar această funcție este un add-on auxiliar asociat camerei de supraveghere, nu un înlocuitor pentru un sistem existent de alarmare.
- Nu s-a solicitat implementare de cod în această etapă; întâi se definitivează cerințele și apoi se sintetizează soluția.
