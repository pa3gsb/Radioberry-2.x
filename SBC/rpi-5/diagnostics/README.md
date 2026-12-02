# Radioberry board-diagnose (rbtest)

Map: `SBC/rpi-5/diagnostics` in Radioberry-2.x. De wikipagina's staan in de wiki van Radioberry-2.x (Radioberry-board-diagnostics en de twee rbtest-pagina's).

Board-diagnose voor de Radioberry (AD9866 + Cyclone 10 LP 10CL016/10CL025) op de Raspberry Pi 5.
Een aparte test-gateware en het Pi-programma `rbtest` testen het board laag voor laag. `rbtest` stopt bij de eerste fout en geeft de waarschijnlijke oorzaak en het eerste meetpunt.

Status: **v0.7, fase 5c (reparatie-hulp)**. Alle lagen 0–8 zijn geïmplementeerd: voorbereiding, FPGA laden met device-herkenning, de SPI-registertest, de Pi-klok, de pennentest, de AD9866-klokketen met SPI, de AD9866-databus, het RX-pad, en de I/O-lijnen met TX-toon.

> v0.6 (lagen 0–8) is getest op een board met een 10CL025 en slaagde volledig, ook met `--tx-active` (TX-toon op 7,1 MHz: +20 dB op RX bij +48 dB). Nog niet getest: `--interactive` en `--ptt-external`. v0.4 (lagen 0–6) is getest op een board met een 10CL025 en slaagde volledig, met en zonder `--tx-active`. Nog te meten: of de RF-uitgang in de standaardmodus van laag 6 (TxDAC/IAMP uit via reg 0x01) echt stil is.


> De Radioberry is open hardware en open software. Borden van andere verkopers worden niet door de ontwerper ondersteund. rbtest helpt je zelf te achterhalen wat er mis is; reparatie is voor eigen rekening en risico.

## Structuur

```
gateware/
  board/        general.tcl, pins.tcl (beta5, incl. extra lijnen), files.tcl, timing.sdc
  rtl/          rbdiag_pkg.sv (registermap), spi_regs.sv, rbdiag_top.sv
  variants/     rbdiag_cl016/ en rbdiag_cl025/ (Quartus-projecten)
  Makefile      bouwt beide varianten en kopieert de .rbf naar rbtest/images/
rbtest/
  src/          main.c, hal.h + hal_rpi5.c, fpga_load.c, layers.c, report.c, regs.h
  images/       rbdiag_cl016.rbf, rbdiag_cl025.rbf (na het bouwen van de gateware)
  Makefile
```

## Gateware bouwen

Je hebt Quartus Prime Lite nodig, versie 20.1 of nieuwer, met Cyclone 10 LP-ondersteuning.

- **Met make** (`quartus_sh` in je PATH): `make -C gateware`
- **In de Quartus-GUI:** open `gateware/variants/rbdiag_cl016/rbdiag.qpf` en compileer. Doe hetzelfde voor `rbdiag_cl025`. Kopieer daarna `build/rbdiag.rbf` naar `rbtest/images/rbdiag_cl016.rbf` en `rbtest/images/rbdiag_cl025.rbf`.

De test-gateware gebruikt de SPI-lijnen, de klokingangen (54, 53, 69, 71) en de Pi-lijnen van de pennentest. Buiten de pennentest sturen alleen de twee heartbeats (BCM23, BCM16). Alle andere pinnen blijven ingang met een zwakke pull-up, net als tijdens het configureren. Voor de veiligheid staat `TXQUIET` standaard laag (TxDAC/IAMP uit, dus er gaat niets de lucht in), en PTT intern/extern en envelope PA/bias worden laag gestuurd. RESET, MODE en TXQUIET van de AD9866 komen uit register AD_PINS.

## rbtest bouwen en draaien (op de Pi 5)

Installeren (bouwt rbtest en zet het programma en de test-gateware op hun plaats):

```
cd rbtest
sudo bash install.sh         # /usr/local/bin/rbtest + /usr/local/share/rbtest/images
```

Of zonder installeren: `make` en daarna `sudo ./rbtest` vanuit deze map (de images staan dan in `rbtest/images`).

Er zijn geen extra libraries nodig. `rbtest` gebruikt de GPIO-uAPI v2 van de kernel (`/dev/gpiochipN`) en spidev, of bit-bang via GPIO als er geen spidev is.

Testen: `sudo rbtest --forum -j rapport.json`. Laag 3 heeft root nodig, omdat de GPCLK via `/dev/mem` in de RP1-registers wordt gezet.

### De Radioberry-driver

rbtest laadt zijn eigen gateware en gebruikt dezelfde SPI- en GPIO-lijnen als de driver. Draait de radioberry-service of is de kernelmodule geladen, dan stopt rbtest die eerst (`systemctl stop radioberry`, `modprobe -r radioberry`). Na de test zet hij ze terug; de driver laadt dan zelf de normale gateware (`/lib/firmware/radioberry.rbf`) in de FPGA. Met `--keep-driver-off` blijft de driver uit, handig als je rbtest een paar keer achter elkaar draait. Lukt terugzetten niet (bijvoorbeeld op een defect board), herstart dan de Pi.

> Het automatisch stoppen en terugzetten (v0.7) is nog niet getest op het image met de radioberry-overlay actief. Daar blijft SPI0 aan de overlay gekoppeld, dus rbtest valt terug op bit-bang via GPIO.

### Opties

De uitvoer van rbtest is Engels (vanaf v0.7). De oude Nederlandse optienamen (`--tx-actief`, `--ptt-extern`, `--interactief`, `--toon`, `--driver-uit`) werken nog steeds.

| Optie | Doet |
| --- | --- |
| `-l, --layer N` | test tot en met laag N |
| `-c, --continue` | niet stoppen bij FAIL |
| `-j, --json BESTAND` | JSON-rapport, bijvoorbeeld om op het forum te plakken |
| `-i, --images MAP` | map met de `.rbf`-bestanden (standaard `images/` naast `rbtest`) |
| `-d, --device` | `auto` (standaard: eerst CL016, dan CL025), `cl016` of `cl025` |
| `-s, --spi` | `auto`, `spidev` of `gpio` |
| `-f, --spi-hz HZ` | SPI-klok, standaard 1 MHz; bij bitfouten eerst 100000 proberen |
| `-r, --raw MAP` | ruwe RX-samples per gain als CSV in MAP |
| `-F`, `--forum` | aan het eind een korte samenvatting om te delen, bijvoorbeeld op een forum (systeem, een regel per laag, hints bij WARN/FAIL; zonder serienummer) |
| `--keep-driver-off` | de Radioberry-driver na de test niet terugzetten |
| `-m`, `--monitor` | na laag 0–3 de AD9866 instellen en elke seconde CLKOUT1, RXCLK en de SPI meten; stoppen met Ctrl-C (zie hieronder) |
| `--tx-active` | TX-pad aan in laag 6 en 8: TX-toon, PTT intern en envelope (eerst een dummyload aansluiten) |
| `--ptt-external` | laag 8 mag PTT extern schakelen (keyt een aangesloten eindtrap!) |
| `--interactive` | laag 8 vraagt om CW L/R, tip en ring te bedienen |
| `--tone MHZ` | frequentie van de TX-toon (standaard 7.1) |
| `--i2c` | BCM2/3 ook testen (alleen als SDA/SCL met IO-13/14 zijn doorverbonden) |
| `-v` | meer uitvoer |

Exitcode: 0 = alles PASS/WARN, 1 = minstens één FAIL, 2 = verkeerde opties.

### Voorbeeld

```
rbtest 0.7.0
[0] preparation                PASS  lines free
     ... loading images/rbdiag_cl016.rbf
[1] loading the FPGA           PASS  368011 bytes in 9.8 s
[1b] device                    PASS  10CL016
[2] SPI registers              PASS  ID=RBT1 v0.6, CE0/CE1 ok, 70 scratch patterns ok
[3] Pi clock pin 54            PASS  10.000 MHz on pin 54; CLKOUT1 76.80 MHz
[4] Pi pins                    PASS  all 12 lines ok in both directions
[5] AD9866 reset               PASS  RESET works: CLKOUT1 76.80 -> 38.400 MHz
...
```

De getallen in dit voorbeeld zijn illustratief.

## Wat de lagen 0–2 doen

- **Laag 0, voorbereiding.** Controleert dat de driver niet geladen is, zoekt de RP1-gpiochip en vraagt de configuratielijnen aan. Leest NSTATUS en CONF_DONE in rust. Test DATA0 en DCLK met de interne pull-up en pull-down van de Pi: een lijn die laag blijft met pull-up wijst op kortsluiting naar GND.
- **Laag 1, FPGA laden.**
  - Stuurt NCONFIG laag en controleert dat NSTATUS volgt.
  - Controleert dat CONF_DONE laag is.
  - Laat NCONFIG los en controleert dat NSTATUS weer hoog wordt.
  - Stuurt de bitstream (LSB eerst) en kijkt elke 4 KB naar NSTATUS. Daarna moet CONF_DONE hoog worden.
  - Elke stap heeft een eigen melding met lijn, pin en voeding. Wordt het CL016-image geweigerd met een configuratiefout, dan probeert hij het CL025-image (laag 1b).
- **Laag 2, SPI-registers.**
  - Leest ID via CE0 en CE1. 0x00000000 wijst op MISO laag, 0xFFFFFFFF op MISO zwevend; afwijkende bits worden ook gemeld.
  - Controleert met CESTAT welke CE de FPGA ziet.
  - Controleert of VERSION bij het geladen image past.
  - Schrijft 70 scratch-patronen via de ene CE en leest ze terug via de andere. Fouten hierbij wijzen op MOSI.

## Wat de lagen 3–4 doen

- **Laag 3, Pi-klok.**
  - Zet GPCLK2 op 10 MHz op BCM6 (header 31 → FPGA-pin 54). Dat gebeurt rechtstreeks via de RP1-registers: clk_sys / 20, met de registers uit `clk-rp1.c` en de adressen uit de radioberry-driver.
  - Controleert via RIO of BCM6 echt wisselt.
  - Meet in de FPGA de frequentie van de Pi-klok en van CLKOUT1 (pin 53 en 69) en RXCLK (pin 71). Dat gaat met gray-tellers, één seconde lang, met een resolutie van ongeveer 1 %.
  - Telt de heartbeats op BCM23 (Pi-klok / 2^20 ≈ 9,5 Hz) en BCM16 (CLKOUT1 / 2^23).
  - Onderscheidt "de Pi geeft geen klok" van "de klok komt niet aan op pin 54". Ontbreekt CLKOUT1, dan volgt een WARN met een verwijzing naar laag 5.
- **Laag 4, Pi-pennen.** Test 12 Pi-lijnen als kale GPIO: BCM4, 5, 12, 13, 16, 17, 18, 19, 20, 21, 23 en 25. DCLK (BCM24) zit er niet in: in passive serial blijft dat een configuratiepin; laag 1 test hem al bij het laden. SDA/SCL (BCM2/3) gaan normaal niet naar de FPGA; met `--i2c` worden ze meegetest voor boards waarop IO-13/14 (FPGA-pin 119/115) met SDA/SCL zijn doorverbonden ("Option I2C by FPGA").
  - Eerst stuurt de FPGA walking-1 en walking-0 en leest de Pi. Daarna stuurt de Pi en leest de FPGA.
  - Per lijn meldt hij: leest steeds 0, leest steeds 1, beweegt mee met een andere lijn (kortsluiting) of onbetrouwbaar. Header-pin en FPGA-pin staan erbij.
  - BCM4 komt op een klokingang (pin 55) en kan alleen van Pi naar FPGA. BCM6 zit niet in deze test; laag 3 dekt die lijn al.
  - Lijnen die bezet zijn worden overgeslagen, met een WARN.

## Wat laag 5 doet

Alle frequenties worden in de FPGA geteld met een gate van 1 s op de Pi-klok. De afwijking in ppm geldt dus ten opzichte van het kristal van de Pi.

- **5, AD9866 reset.**
  - Pulst RESET via FPGA-pin 114.
  - CLKOUT1 moet daarna van 76,8 MHz (oude instelling) naar 38,4 MHz gaan; daarmee is de RESET-lijn bewezen.
  - Controleert ook of pin 69 hetzelfde telt als pin 53.
- **5a, TCXO via RXCLK.** Zet reg 0x05 bit 2: RXCLK (pin 71) geeft dan de TCXO rechtstreeks door, met de afwijking in ppm. Geen klok op pin 71 terwijl CLKOUT1 loopt, geeft alleen een WARN, want de normale gateware gebruikt RXCLK niet.
- **5b, SPI schrijven.** Schrijft 0x04 = 0x36 en 0x06 = 0x14 (zoals `ad9866ctrl.v`). CLKOUT1 moet naar 76,8 MHz gaan. Blijft hij 38,4 MHz, dan komt het schrijven niet aan (SEN/SCLK/SDIO op pin 65/66/68).
- **5c, read-back.** Zet 4-wire SPI aan (0x00 = 0x80) en leest via SDO (pin 67):
  - eerst reg 0x04, reg 0x06 en de standaardwaarde van reg 0x08;
  - daarna 20 walking-patronen op reg 0x08, waarna de standaardwaarde wordt teruggezet.
  - Steeds 0xFF betekent dat SDO onderbroken is (SDO heeft een pull-up in de FPGA); steeds 0x00 betekent dat SDO vast laag zit.
- **5d, FPGA-PLL.** Een test-PLL op pin 53, met exact de instellingen van `ad9866pll.v`, maakt onder meer `clk_2x` (153,6 MHz) en `clk_internal` (×25/192, zo goed als de PLL-tellers kunnen; zie de PLL-samenvatting in `rbdiag.fit.rpt`). Gecontroleerd worden de lock en beide frequenties.

## Wat laag 6 doet

- De AD9866 gaat in digitale loopback: reg 0x0D = 0x43, met dezelfde interface-instellingen als `ad9866ctrl.v` (0x0C = 0x43, 0x0D = 0x03) plus bit 6.
- De FPGA stuurt 12-bit woorden als twee nibbles over TX[5:0], met TXSYNC. Hij leest RX[5:0] terug op `clk_2x`. Zenden, lezen, PLL-instellingen en I/O-registers zijn gelijk aan de normale gateware.
- **Eerst:** komen er woorden binnen? In 10 ms horen dat er ongeveer 768.000 te zijn. Zo niet, dan zit het probleem in RXSYNC (pin 77) of TXSYNC (pin 76).
- **Statisch:** 24 walking-patronen (walking-1 en walking-0 over de 12 bits). Per lijn meldt hij: leest 0, leest 1 of wisselend fout. Omgedraaide nibbles worden apart herkend.
- **Dynamisch:** afwisselende patronen en een teller, samen ruim 15 miljoen woorden. Statisch goed maar dynamisch fout wijst op timing of signaalkwaliteit.
- Bit k en k+6 delen ADIO-lijn k. De loopback kan TX[k] (pin 99, 100, 101, 103, 105, 106) en RX[k] (pin 80, 83, 85, 86, 87, 98) niet uit elkaar houden, dus het rapport noemt beide.
- Met TXQUIET laag geeft de AD9866 geen TX-data door; dat is gemeten op een goed board. Daarom gaat TXQUIET tijdens laag 6 hoog. Standaard worden TxDAC en IAMP via reg 0x01 bit 6 uitgezet (PWR_DWN ligt aan GND) en staat de TX-gain op het minimum. Met `--tx-active` blijven TxDAC en IAMP aan en komen de testpatronen op de RF-uitgang; sluit daarvoor een dummyload aan. Na de test staat alles weer stil.

## Wat laag 7 doet

Test zonder antenne, of met 50 Ω op de RX-ingang. De digitale bus is in laag 6 al bewezen, dus een fout hier zit in het analoge deel.

- **Instellingen:** het RX-pad wordt ingesteld zoals in `ad9866ctrl.v`: 0x07 = 0x21 (offsetkalibratie, filter aan), 0x08 = 0x40, 0x0B = 0x00 en 0x0D = 0x03 (geen loopback).
- **Opname:** bij vier PGA-standen (−12, +12, +36 en +48 dB) neemt de FPGA 16384 ruwe samples op (76,8 Msps). Ze worden via SPI uitgelezen, twee samples per frame.
- **Per stand:** DC, ruis (RMS, ook in dBFS), min/max en clipping. Met `--raw MAP` worden de samples als CSV bewaard.
- **ADC-bits:** bij de hoogste gain zonder clipping moet elk bit dat ruim onder de ruis ligt, bewegen.
- **PGA:** de ruis moet meegroeien met de gain. Een factor < 2 tussen −12 en +48 dB geeft een FAIL (RX-ingang, filter of PGA). Een factor < 5 geeft een WARN.
- **FFT:** 16384 punten met een Hann-venster, 4,69 kHz per bin. Hij toont de vijf sterkste lijnen die meer dan 15 dB boven de ruisvloer uitkomen. Die zijn ter informatie, bijvoorbeeld storing van de Pi of de klokken.
- **WARN** bij clipping al op −12 dB (sterk signaal op de ingang) of een DC-offset groter dan 50 LSB.

De eerste goede boards leveren de referentiewaarden voor ruis en stoorlijnen. Daarna kunnen de grenzen strakker.

## Wat laag 8 doet

PTT intern/extern en envelope PA/bias zijn uitgangen van de FPGA, actief hoog (zoals `control.v`). Ze worden gestuurd en via dezelfde pin teruggelezen. Tip/ring en CW L/R zijn ingangen met een pull-up, dus open is 1.

- **Standaard:**
  - alle uitgangen laag, en controleren dat ze laag teruglezen (zo niet: kortsluiting naar 3V3);
  - de ingangen moeten in rust hoog zijn (zo niet: WARN, want er is een toets ingedrukt of de lijn is kortgesloten naar GND).
- **`--tx-active`:**
  - PTT intern, env PA en env bias gaan even hoog en moeten hoog teruglezen;
  - plus de TX-toon (8a): een NCO-sinus (standaard 7,1 MHz, −6 dBFS, minimale TX-gain) via het TX-pad;
  - het RX-pad meet de overspraak naar de RX-ingang, zonder toon, met toon en met toon plus PTT intern;
  - sluit hiervoor een dummyload aan.
- **`--ptt-external`:** schakelt ook PTT extern. Dat keyt een aangesloten eindtrap!
- **`--interactive`:** vraagt om CW L, CW R, tip en ring één voor één te bedienen, en wacht per ingang 10 s op een wissel.

## Monitor (`--monitor`)

Voor het zoeken naar wiebelende en thermische verbindingen. rbtest draait eerst de lagen 0–3, zet dan de AD9866 net als laag 5 op CLKOUT1 76,8 MHz en meet daarna elke seconde:

- CLKOUT1 op FPGA-pin 53 en RXCLK op pin 71;
- de SPI naar de AD9866 (reg 0x08 schrijven en via SDO teruglezen, 0x55 en 0xAA om en om);
- reg 0x04. Is die niet meer 0x36, dan is de AD9866 herstart (voeding of RESET even weg); rbtest meldt dat en stelt hem opnieuw in.

Elke regel toont de toestand (OK, NO CLOCK, AD9866 RESTARTED, WRONG CLOCK, NO SPI). Bij een wisseling staat erachter hoe lang de vorige toestand duurde. Na Ctrl-C volgt een samenvatting: aantal metingen, hoe vaak de klok wegviel, herstarts, SPI-fouten en het bereik van CLKOUT1 in ppm.

Werkwijze: start `sudo ./rbtest --monitor`, koel de AD9866 met koudespray en verwarm hem daarna voorzichtig met een föhn. Valt de klok weg bij warmte en komt hij terug bij koelen, dan is het een thermisch contact (EPAD of een pin).

## SPI-protocol en registers (v0.6)

SPI-mode 3, zoals de radioberry-driver. Een frame is 5 bytes, MSB eerst: een commando (bit 7 = lezen, bit 6–0 = adres) gevolgd door 4 databytes. CE0 en CE1 geven in v0.1 toegang tot dezelfde registers. De SPI-slave draait alleen op SCLK, dus er is geen andere klok nodig.

| Adres | Naam | R/W | Inhoud |
| --- | --- | --- | --- |
| 0x00 | ID | R | `0x52425431` ("RBT1") |
| 0x01 | VERSION | R | bit 31 = CL025, 15–8 major, 7–0 minor |
| 0x02 | SCRATCH | R/W | vrij te schrijven |
| 0x03 | CLKSTAT | R | 4 gray-tellers (per 2^16 perioden): 31–24 pin 54 (Pi), 23–16 pin 53, 15–8 pin 69, 7–0 pin 71 |
| 0x04 | CTRL | R/W | bit 0 = pennentest (anders sturen alleen de heartbeats), bit 1 = test-PLL in reset |
| 0x05 | GATE | R/W | gate-lengte in Pi-klokperioden (standaard 10 000 000 = 1 s) |
| 0x06 | MEASURE | R/W | schrijven: meting starten; lezen: bit 0 klaar, bit 8 test-PLL locked |
| 0x08–0x0C | CNT | R | tellerstanden: pin 53, 69, 71, PLL c0, PLL c1 |
| 0x07 | CESTAT | R | bit 1 = CE1, bit 0 = CE0 aan het begin van het frame (actief laag) |
| 0x10 | AD_CMD | R/W | AD9866-transactie: bit 15 R/W, 12–8 adres, 7–0 data; schrijven = starten |
| 0x11 | AD_RES | R | bit 31 bezig, 7–0 gelezen byte |
| 0x12 | AD_PINS | R/W | bit 0 RESET (1 = los), bit 1 MODE, bit 2 TXQUIET_n (standaard 0x3: TX stil) |
| 0x20 | LB_CTRL | R/W | TX-generator: bit 2–0 modus (0 uit, 1 vast, 2 afwisselend, 3 teller, 4 NCO-toon), bit 4 checker aan |
| 0x21 | LB_PAT | R/W | 12-bit patroon |
| 0x22 | LB_WORDS | R | gecontroleerde woorden |
| 0x23 | LB_ERRS | R | foute woorden |
| 0x24 | LB_BITS | R | 11–0 foutbits (OR), 27–16 laatst ontvangen woord |
| 0x26 | LB_CLR | W | statistiek wissen |
| 0x28 | CAP_CTRL | R/W | RX-opname: schrijven = start (16384 samples); lezen: bit 0 klaar |
| 0x29 | CAP_ADDR | R/W | leespositie (0–8191, twee samples per adres) |
| 0x30 | TX_NCO | R/W | TX-toon: fase-stap per woord (f = waarde × 76,8 MHz / 2^32) |
| 0x31 | IO_OUT | R/W | bit 0 PTT intern, 1 PTT extern, 2 env PA, 3 env bias (standaard 0) |
| 0x32 | IO_IN | R | bit 0 tip, 1 ring, 2 CW L, 3 CW R; 7–4 teruggelezen uitgangen |
| 0x33 | TX_AMP | R/W | amplitude van de TX-toon (0–2047) |
| 0x2A | CAP_DATA | R | 11–0 sample 2n, 27–16 sample 2n+1; daarna schuift de positie op |
| 0x18 | PIN_DIR | R/W | per BCM-nummer: 1 = FPGA stuurt (alleen in pennentest) |
| 0x19 | PIN_IO | R/W | schrijven: uitgangswaarde per BCM; lezen: gemeten niveau per BCM |

## Aandachtspunten

- **PTT en envelope in oudere versies.** Tot en met v0.5 waren PTT intern/extern en envelope PA/bias in de test-gateware niet aangesloten. Ze stonden daardoor op de zwakke pull-up, dus hoog, en die lijnen zijn actief hoog. Een eindtrap aan PTT extern kan tijdens die tests dus gekeyed zijn. Vanaf v0.6 worden ze laag gestuurd.

- **NCONFIG** heeft op het board geen pull-up. `rbtest` houdt hem hoog zolang het draait en zet bij afsluiten de interne pull-up van de Pi aan. Of die blijft staan nadat de lijn is vrijgegeven, moet op de Pi 5 nog blijken. Daarom laadt elke run de FPGA opnieuw.
- **Laden via de GPIO-uAPI** kost twee ioctl's per bit, naar verwachting enkele seconden tot een paar tientallen seconden. Fase 2 voegt directe RP1-registertoegang toe (ook nodig voor de GPCLK); daarmee wordt dit sneller.

## Volgende fase

Fase 6 is de uitrol: een pakket of installatie zoals voor de normale driver, uitleg op de wiki, de wikipagina's (map `wiki/`), en daarna de port naar de radioberry-hub-2350.

In fase 2 is de test-PLL vervallen: de Pi-klok gaat rechtstreeks de FPGA in. Dat is eenvoudiger, en zo kan pin 54 geen PLL-ingang en logica-ingang tegelijk zijn.

Het volledige plan staat in het Claude-document "Radioberry board-diagnose: test-gateware + Pi-programma".

## Open punten wiki

- Het CL016-voorbeeld op de pagina rbtest-repair-with-monitor aanvullen met de uitkomst van de reflow.
- De referentiewaarden op Radioberry-board-diagnostics aanvullen met een goed CL016-board.
