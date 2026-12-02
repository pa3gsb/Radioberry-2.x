## Bouwt de test-gateware voor beide FPGA-varianten en zet de .rbf-bestanden
## in rbtest/images/.

all:
	$(MAKE) -C variants/rbdiag_cl016
	$(MAKE) -C variants/rbdiag_cl025

clean:
	$(MAKE) -C variants/rbdiag_cl016 clean
	$(MAKE) -C variants/rbdiag_cl025 clean

.PHONY: all clean
