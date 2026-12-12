# Banc de test : le VRAI moteur de types sur un mock de l'API Tcl (tclInt.h factice).
CFLAGS = -std=gnu11 -g -fsanitize=address,undefined -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Istub -I..
CORE = mocktcl.c mockvars.c ../tclTypes.c ../tclTypeParse.c ../tclTypeGeneric.c ../tclAnnotObj.c
export ASAN_OPTIONS = detect_leaks=0

all: check types stress unwrap var cmd

check:
	for f in tclTypeParse tclTypeGeneric tclTypes tclTypedVar tclAnnotObj tclTypePath; do \
	  gcc -std=c11 -fsyntax-only -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Istub -I.. ../$$f.c || exit 1; done

types:
	gcc $(CFLAGS) test_types.c $(CORE) ../tclTypePath.c -o test_types -lm && ./test_types

stress:
	gcc $(CFLAGS) stress.c $(CORE) -o stress -lm && ./stress

unwrap:
	gcc $(CFLAGS) test_unwrap.c $(CORE) -o test_unwrap -lm && ./test_unwrap

var:
	gcc $(CFLAGS) test_var.c $(CORE) ../tclTypePath.c -o test_var -lm && ./test_var

cmd:
	gcc $(CFLAGS) test_cmd.c $(CORE) ../tclTypePath.c -o test_cmd -lm && ./test_cmd
