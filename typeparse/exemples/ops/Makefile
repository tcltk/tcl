# make TCL=/chemin/vers/les/sources/tcl   (generic/ et unix/ ou win/ construits)
# Windows (MSYS2) : make TCL=... TCLLIB=$(TCL)/win EXT=.dll
TCL ?= ../../../tm
TCLLIB ?= $(TCL)/unix
EXT ?= .so
CFLAGS = -O2 -fPIC -I$(TCL)/generic -I. -DUSE_TCL_STUBS
libproduits$(EXT): produits_ordinaires.c
	$(CC) $(CFLAGS) -shared -o $@ $< -L$(TCLLIB) -ltclstub
clean:
	rm -f libproduits$(EXT)
