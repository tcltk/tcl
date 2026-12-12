# simulateur.tcl --
#
# FR : Un Arduino Uno simulé, pour essayer la démo sans carte. Il lit les
#      octets EXACTEMENT comme arduino.ino (binary scan, octet par octet,
#      sans nos types) : si le type Tcl et la struct C divergeaient, la démo
#      le verrait. Broches 0..19 (A0..A5 = 14..19), PWM sur 3 5 6 9 10 11.
#      A0 simule un potentiomètre qu'on tourne : 0, 200, 400... 1000, 0...
#
# EN : A simulated Arduino Uno, to try the demo without a board. It reads
#      bytes EXACTLY like arduino.ino (binary scan, byte by byte, without our
#      types): if the Tcl type and the C struct diverged, the demo would show
#      it. Pins 0..19 (A0..A5 = 14..19), PWM on 3 5 6 9 10 11. A0 simulates a
#      potentiometer being turned: 0, 200, 400... 1000, 0...

namespace eval sim {
    variable entree; variable sortie
    variable modes [dict create]
    variable niveaux [dict create]
    variable pot 0
    variable corrompre 0        ;# FR: corrompre la prochaine réponse / EN: corrupt next reply
    variable TAILLES {1 2 2 2 3 1 4 2}   ;# FR: genre -> taille du corps / EN: kind -> body size
    variable PWM {3 5 6 9 10 11}
}

proc sim::brancher {e s} {
    variable entree $e
    variable sortie $s
    foreach c [list $e $s] {fconfigure $c -translation binary -buffering none}
}

proc sim::repondre {genre statut valeur} {
    variable sortie; variable corrompre
    set utile [binary format cucusu $genre $statut $valeur]
    set s 0
    binary scan $utile cu* vals
    foreach v $vals {set s [expr {$s ^ $v}]}
    if {$corrompre} {set s [expr {$s ^ 0xff}]; set corrompre 0}
    puts -nonewline $sortie "\x55$utile[binary format cu $s]"
    flush $sortie
}

# FR : traite UNE requête (appelé par le client après chaque envoi)
# EN : handles ONE request (called by the client after each send)
proc sim::servir {} {
    variable entree; variable TAILLES; variable modes; variable niveaux
    variable pot; variable PWM
    # FR : attendre l'octet de début / EN: wait for the start byte
    while {[set c [read $entree 1]] ne "\xaa"} {
	if {$c eq ""} return
    }
    binary scan [read $entree 1] cu genre
    if {![dict exists $TAILLES $genre]} {
	repondre $genre 2 0
	return
    }
    set corps [read $entree [dict get $TAILLES $genre]]
    binary scan [read $entree 1] cu somme
    set s $genre
    binary scan $corps cu* vals
    foreach v $vals {set s [expr {$s ^ $v}]}
    if {$s != $somme} {repondre $genre 3 0; return}
    lassign $vals broche arg
    if {$broche > 19} {repondre $genre 1 0; return}
    switch $genre {
	1 { dict set modes $broche [lindex {INPUT OUTPUT INPUT_PULLUP} $arg]
	    puts "     (sim) pinMode($broche, [dict get $modes $broche])"
	    repondre 1 0 0 }
	2 { dict set niveaux $broche $arg
	    puts "     (sim) digitalWrite($broche, [lindex {LOW HIGH} $arg])"
	    repondre 2 0 0 }
	3 { if {$broche < 14} {repondre 3 1 0; return}
	    set v [expr {$broche == 14 ? $pot : 512}]
	    if {$broche == 14} {set pot [expr {($pot + 200) % 1200}]}
	    puts "     (sim) analogRead(A[expr {$broche - 14}]) = $v"
	    repondre 3 0 $v }
	4 { if {$broche ni $PWM} {repondre 4 1 0; return}
	    dict set niveaux $broche $arg
	    puts "     (sim) analogWrite($broche, $arg)"
	    repondre 4 0 0 }
    }
}
