set_time_format -unit ns -decimal_places 3

# SPI0 van de Pi. rbtest gebruikt standaard 1 MHz; de constraint laat 10 MHz toe.
create_clock -name pi_spi_sck -period 100.000 [get_ports pi_spi_sck]

# GPCLK2 van de Pi (10 MHz) op pin 54.
create_clock -name pi_clk     -period 100.000 [get_ports pi_rx_clk]

# AD9866 CLKOUT1: 38,4 MHz na reset, 76,8 MHz na de init. Krap genomen.
create_clock -name ad_clk53   -period 13.020  [get_ports rffe_ad9866_clk76p8]
create_clock -name ad_clk69   -period 13.020  [get_ports rffe_ad9866_clkout1b]
# RXCLK: nibble-rate, tot 2 x 76,8 MHz.
create_clock -name ad_rxclk   -period 6.510   [get_ports rffe_ad9866_rxclk]

derive_pll_clocks

# AD9866-databus: virtuele klokken en I/O-vertragingen zoals in radioberry-pio.
create_clock -name virt_ad9866_rxclk_rx -period 153.600MHz
create_clock -name virt_ad9866_rxclk_tx -period 153.600MHz
derive_clock_uncertainty

# Alle klokken zijn onderling asynchroon; overgangen lopen via synchronizers,
# gray-code of toggle-handshakes, en tellerstanden worden pas gelezen als ze
# stilstaan. Ook de test-PLL-uitgangen worden alleen geteld.
set_clock_groups -asynchronous \
  -group [get_clocks pi_spi_sck] \
  -group [get_clocks pi_clk] \
  -group [get_clocks ad_clk53] \
  -group [get_clocks {*u_pll*clk[0]}] \
  -group [get_clocks {*u_pll*clk[1] virt_ad9866_rxclk_rx virt_ad9866_rxclk_tx}] \
  -group [get_clocks {*u_pll*clk[2]}] \
  -group [get_clocks {*u_pll*clk[3]}] \
  -group [get_clocks {*u_pll*clk[4]}] \
  -group [get_clocks ad_clk69] \
  -group [get_clocks ad_rxclk]

# De chip-selects zijn asynchroon (ook gebruikt als reset van de SPI-slave).
set_false_path -from [get_ports {pi_spi_ce[*]}]

set_input_delay  -add_delay -max -clock virt_ad9866_rxclk_rx 5.0 [get_ports {rffe_ad9866_rxsync rffe_ad9866_rx[*]}]
set_input_delay  -add_delay -min -clock virt_ad9866_rxclk_rx 0.0 [get_ports {rffe_ad9866_rxsync rffe_ad9866_rx[*]}]
set_output_delay -add_delay -max -clock virt_ad9866_rxclk_tx 2.5 [get_ports {rffe_ad9866_txsync rffe_ad9866_tx[*]}]
set_output_delay -add_delay -min -clock virt_ad9866_rxclk_tx 0.0 [get_ports {rffe_ad9866_txsync rffe_ad9866_tx[*]}]

# Statische I/O voor diagnose: geen I/O-timing nodig.
set_false_path -to   [get_ports {rffe_ad9866_rst_n rffe_ad9866_mode rffe_ad9866_txquiet_n}]
set_false_path -to   [get_ports {rffe_ad9866_sen_n rffe_ad9866_sclk rffe_ad9866_sdio}]
set_false_path -from [get_ports rffe_ad9866_sdo]
set_false_path -to   [get_ports pi_spi_miso]
set_false_path -from [get_ports pi_spi_mosi]
set_false_path -from [get_ports {pi_i2c_* pi_tx_* pi_cwr pi_cwl pi_spare* pi_rx_data[*] pi_rx_samples}]
set_false_path -to   [get_ports {pi_i2c_* pi_tx_* pi_cwr pi_cwl pi_spare* pi_rx_data[*] pi_rx_samples}]
