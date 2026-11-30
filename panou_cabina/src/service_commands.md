# Comenzi Service — Panou Cabină

Comenzile se trimit pe serial ca linii terminate cu `CR` sau `LF`. Parserul este case-sensitive și ignoră spațiile de la începutul liniei. Baud rate-ul configurat este `115200`.

Specificația țintă (sursa de adevăr) este `service-box2/src/service_commands.md`; acest document reflectă protocolul aplicat pe **panou cabină** și lista TODO de implementare.

## Schemă de numerotare

| Grup | Interval | Conținut |
| --- | --- | --- |
| 0 — Comenzi principale | `mb_00` – `mb_01` | Intrare / ieșire Service Mode |
| 1 — Flash firmware | `mb_02` | Reset în bootloader USB pentru programare |
| 2 — Setări persistente | `mb_11` – `mb_12`, `mb_30` | Număr ascensor, gain audio, default-uri |
| 6 — COMM și contoare RX | `mb_61` – `mb_68` | Pagină COMM și control contoare de comunicație |
| 8 — Audio SD / LittleFS | `mb_83` – `mb_84` | Listare și redare fișiere audio de pe SD sau LittleFS |

Parserul recunoaște **exclusiv** forma `mb_NN`; nu există aliasuri.

**Convenție de răspuns:** confirmări cu `ACK_NN` (`NN` = numărul comenzii); interogările răspund cu `OK ...`.

Comenzile marcate **necesită Service activ** răspund cu `ERR 03 NOT_IN_SERVICE` dacă Service Mode nu este activ. Coada de comenzi acceptă o singură comandă în așteptare; o comandă queued primită cât timp coada este ocupată răspunde cu `ERR 02 BUSY`. O comandă nerecunoscută răspunde cu `ERR 01 UNKNOWN_CMD`.

## Grup 0 — Comenzi principale

| Comandă | Cerință | Răspuns / efect |
| --- | --- | --- |
| `mb_01` | Oricând | Activează Service Mode; identifică panoul, de exemplu `C_01_1.01` (tip, variantă hardware, variantă firmware). |
| `mb_00` | Oricând | Dezactivează Service Mode; `ACK_00`. |

## Grup 1 — Flash firmware

| Comandă | Cerință | Răspuns / efect |
| --- | --- | --- |
| `mb_02` | Service activ | `ACK_02`, apoi reset în bootloader USB (dispozitivul se re-enumerază ca volum MSC `RPI-RP2`, pentru flash-uire firmware de pe Service Box). ACK-ul poate lipsi dacă resetul survine înainte de golirea FIFO-ului USB; confirmarea reală pentru box este detach-ul CDC. |

## Grup 2 — Setări persistente (flash protejat)

Valorile sunt stocate în zona de flash protejată (ultimul sector, în afara imaginii de firmware) și **nu se pierd la update-ul de firmware prin .uf2**. Toate comenzile din această secțiune necesită Service Mode activ și sunt executate direct în parserul serial.

Argumentul numeric poate fi trimis simplu (`mb_04 0.60`) sau încadrat de markerele protocolului (`mb_04 <0.60>`, `mb_04<0.60>`) — markerele sunt eliminate la parsare.

| Comandă | Efect / răspuns |
| --- | --- |
| `mb_11` | Interoghează numărul ascensorului: `OK LIFT <n>`. |
| `mb_11 <n>` | Setează numărul ascensorului (`1`–`65535`) și îl salvează în flash; `ACK_11 <n>`. Valori invalide: `ERR 08 INVALID_PARAM`. |
| `mb_12` | Interoghează gain-ul audio: `OK GAIN <x.xx>`. |
| `mb_12<x.xx>` sau `mb_12 <x.xx>` | Setează gain-ul audio (`0.00`–`4.00`), îl aplică imediat pe ieșirea I2S și îl salvează în flash; `ACK_12 <x.xx>`. Valori invalide: `ERR 08 INVALID_PARAM`. |
| `mb_30` | Revine la default-urile din `Config.h` (număr ascensor + gain) și le persistă; `ACK_30`. |

## Grup 6 — COMM și contoare RX

Panoul de cabină are un singur canal RX, deci Service Box trimite ținta `1`.

| Comandă | Efect / răspuns |
| --- | --- |
| `mb_61 1` | Afișează pe LCD contoarele RX `Total`, `Valid`, `Timeout`, `Format`, `CRC`, `Data`; `ACK_61 1`. Necesită Service activ. |
| `mb_62 1` | Închide pagina contoarelor și revine la afișarea normală; `ACK_62 1`. Necesită Service activ. |
| `mb_63 1` | Pornește numărarea; `ACK_63 1`. |
| `mb_64 1` | Oprește numărarea fără să șteargă valorile; `ACK_64 1`. |
| `mb_65 1` | Resetează valorile fără să schimbe starea ON/OFF; `ACK_65 1`. |
| `mb_66 1` | Afișează pagina `RawComm` cu poziția, destinația, direcția, starea și ocuparea ascensorului; `ACK_66 1`. Necesită Service activ. |
| `mb_66 0` | Închide pagina `RawComm` și revine la afișarea normală; `ACK_66 0`. Necesită Service activ. |

## Grup 8 — Audio SD

Interogarea `mb_83` este disponibilă oricând, fără Service Mode. Redarea `mb_83 nn` necesită Service Mode activ și este accesibilă numai pe canalul serial (nu și din interfața web).

| Comandă | Efect / răspuns |
| --- | --- |
| `mb_83` | Scanează cardul SD și listează fișierele audio cu nume valid. Răspunde cu `OK SD COUNT n`, apoi câte un `OK SD FILE nn filename size` pentru fiecare fișier (`nn` = ID `01`–`31`, `size` în octeți). |
| `mb_83 nn` | Redă fișierul WAV cu ID-ul `nn` (`01`–`31`) prin streaming de pe SD către I2S. Format acceptat: PCM mono 16 kHz/16-bit. Necesită Service Mode. Răspunde `ACK_83 nn` când pornește redarea. |

## Grup 8 — Audio LittleFS

Comanda `mb_84 nn` redă slotul WAV `nn` (`01`–`31`) din LittleFS prin I2S și este disponibilă fără Service Mode, pe serial și din interfața web după autentificare. Citește numai chunk-ul audio validat și folosește ring-buffer-ul audio; nu citește de pe SD. Răspunde `ACK_84 nn` la pornire.

## Erori comune

| Răspuns | Semnificație |
| --- | --- |
| `ERR 01 UNKNOWN_CMD` | Comandă necunoscută, neimplementată pe acest tip de panou sau scrisă cu altă capitalizare. |
| `ERR 02 BUSY` | Coada de comenzi este ocupată sau redarea audio este deja activă. |
| `ERR 03 NOT_IN_SERVICE` | Comanda necesită Service Mode activ. |
| `ERR 05 SD_*` | Card indisponibil, fișier lipsă/duplicat sau WAV incompatibil; detaliul urmează după `SD_`. |
| `ERR 05 FS_*` | LittleFS indisponibil, slot lipsă sau WAV invalid în copia flash. |
| `ERR 08 INVALID_PARAM` | Parametru în afara intervalului valid (număr ascensor sau gain). |

## TODO implementare

Alinierea implementării la protocolul Service Box:

- [x] **`mb_02`:** parserul recunoaște comanda și răspunde `ACK_02` înainte de resetul în bootloader USB. Markerii `DBG P0/S1/S3/S4` rămân pentru diagnosticare; Service Box îi ignoră când așteaptă ACK-ul.
- [ ] **`mb_01` / `mb_00`:** păstrate, dar `mb_00` trebuie să răspundă `ACK_00` (azi `ACK SRV EXIT`). De eliminat aliasurile `SRV ENTER` / `SRV EXIT`.
- [ ] **De eliminat din parser** până la definirea grupurilor viitoare: `MCU *`. Vor răspunde temporar `ERR 01 UNKNOWN_CMD`. `mb_com`, `mb_com_out`, `mb_com_status` și `mb_com_status_out` au fost înlocuite/eliminate; contoarele RX folosesc `mb_61`–`mb_65`.
