## quartus_sh moet in je PATH staan (Quartus Prime Lite 20.1 of nieuwer)

all: build/rbdiag.rbf

build/rbdiag.rbf:
	quartus_sh --flow compile rbdiag -c rbdiag
	cp build/rbdiag.rbf ../../../rbtest/images/rbdiag_cl025.rbf

clean:
	rm -rf build db incremental_db

.PHONY: all clean
