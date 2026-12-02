# Pinning Radioberry beta5 (10CL016 / 10CL025, E144)
#
# Basis: Hermes-Lite2 gateware/boards/radioberry-pio/pins.tcl.
# Aangevuld uit het beta5-schema met lijnen die de normale gateware niet
# gebruikt maar die wel gerouteerd zijn (gemarkeerd met "extra").
# Toewijzingen aan poorten die de huidige top-level niet heeft, geven in
# Quartus alleen een waarschuwing; zo blijft dit bestand voor alle fases gelijk.

# --- Pi <-> FPGA: SPI0 ------------------------------------------------------
set_location_assignment PIN_58 -to pi_spi_sck          ;# BCM11, header 23
set_location_assignment PIN_60 -to pi_spi_mosi         ;# BCM10, header 19
set_location_assignment PIN_59 -to pi_spi_miso         ;# BCM9,  header 21
set_location_assignment PIN_51 -to pi_spi_ce[0]        ;# BCM8,  header 24
set_location_assignment PIN_50 -to pi_spi_ce[1]        ;# BCM7,  header 26

# --- Pi <-> FPGA: overige lijnen (pennentest, fase 2) ------------------------
set_location_assignment PIN_54  -to pi_rx_clk          ;# BCM6,  header 31, GPCLK2 (klokingang)
set_location_assignment PIN_55  -to pi_tx_clk          ;# BCM4,  header 7,  GPCLK0 (klokingang)
set_location_assignment PIN_31  -to pi_rx_samples      ;# BCM25, header 22
set_location_assignment PIN_33  -to pi_rx_data[0]      ;# BCM18, header 12
set_location_assignment PIN_44  -to pi_rx_data[1]      ;# BCM19, header 35
set_location_assignment PIN_43  -to pi_rx_data[2]      ;# BCM20, header 38
set_location_assignment PIN_42  -to pi_rx_data[3]      ;# BCM21, header 40
set_location_assignment PIN_32  -to pi_tx_data         ;# BCM5,  header 29
set_location_assignment PIN_49  -to pi_tx_ready        ;# BCM12, header 32
set_location_assignment PIN_113 -to pi_cwl             ;# BCM17, header 11
set_location_assignment PIN_13  -to pi_cwr             ;# BCM13, header 33 (= DATA0 tijdens config)
set_location_assignment PIN_39  -to pi_spare0          ;# BCM23, header 16 (extra) heartbeat Pi-klok
set_location_assignment PIN_46  -to pi_spare1          ;# BCM16, header 36 (extra) heartbeat AD9866-klok
set_location_assignment PIN_119 -to pi_i2c_sda         ;# BCM2,  header 3  (extra, via IO-13)
set_location_assignment PIN_115 -to pi_i2c_scl         ;# BCM3,  header 5  (extra, via IO-14)

# --- AD9866 -----------------------------------------------------------------
set_location_assignment PIN_53  -to rffe_ad9866_clk76p8   ;# CLKOUT1
set_location_assignment PIN_69  -to rffe_ad9866_clkout1b  ;# CLKOUT1, tweede ingang (extra)
set_location_assignment PIN_71  -to rffe_ad9866_rxclk
set_location_assignment PIN_72  -to rffe_ad9866_txquiet_n
set_location_assignment PIN_76  -to rffe_ad9866_txsync
set_location_assignment PIN_77  -to rffe_ad9866_rxsync
set_location_assignment PIN_111 -to rffe_ad9866_mode
set_location_assignment PIN_114 -to rffe_ad9866_rst_n
set_location_assignment PIN_65  -to rffe_ad9866_sen_n
set_location_assignment PIN_66  -to rffe_ad9866_sclk
set_location_assignment PIN_67  -to rffe_ad9866_sdo       ;# (extra) read-back
set_location_assignment PIN_68  -to rffe_ad9866_sdio

set_location_assignment PIN_80  -to rffe_ad9866_rx[0]
set_location_assignment PIN_83  -to rffe_ad9866_rx[1]
set_location_assignment PIN_85  -to rffe_ad9866_rx[2]
set_location_assignment PIN_86  -to rffe_ad9866_rx[3]
set_location_assignment PIN_87  -to rffe_ad9866_rx[4]
set_location_assignment PIN_98  -to rffe_ad9866_rx[5]

set_location_assignment PIN_99  -to rffe_ad9866_tx[0]
set_location_assignment PIN_100 -to rffe_ad9866_tx[1]
set_location_assignment PIN_101 -to rffe_ad9866_tx[2]
set_location_assignment PIN_103 -to rffe_ad9866_tx[3]
set_location_assignment PIN_105 -to rffe_ad9866_tx[4]
set_location_assignment PIN_106 -to rffe_ad9866_tx[5]

# --- Radioberry I/O ---------------------------------------------------------
set_location_assignment PIN_144 -to io_pa_exttr
set_location_assignment PIN_143 -to io_pa_inttr
set_location_assignment PIN_136 -to io_pwr_envpa
set_location_assignment PIN_137 -to io_pwr_envbias
set_location_assignment PIN_120 -to io_phone_tip
set_location_assignment PIN_121 -to io_phone_ring
set_location_assignment PIN_141 -to io_cwl
set_location_assignment PIN_142 -to io_cwr

# --- Pin-instellingen ---------------------------------------------------------
set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to io_phone_ring
set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to io_phone_tip
set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to io_pa_exttr
set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to io_pa_inttr
set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to io_pwr_envpa
set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to io_pwr_envbias
set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to io_cwl
set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to io_cwr
# AD9866-databus: I/O-registers zoals in de normale gateware (radioberry-pio),
# zodat de test dezelfde timing heeft.
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to rffe_ad9866_tx[*]
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to rffe_ad9866_txsync
set_instance_assignment -name FAST_INPUT_REGISTER ON  -to rffe_ad9866_rx[*]
set_instance_assignment -name FAST_INPUT_REGISTER ON  -to rffe_ad9866_rxsync
# SDO is buiten een leesactie hoogohmig: met pull-up leest een losse SDO als 0xFF.
set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to rffe_ad9866_sdo
