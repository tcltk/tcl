# fauxtext.tcl -- un faux widget text, sans Tk, pour les tests.
#
#   Imite ce dont te::rendre, te::habiller et te::lire se servent : insert
#   end, configure (sans effet), tag configure | bind | add | remove | names,
#   get, dump -text -tag ; un index « 1.0 + N chars ». Le contenu est une
#   suite de caractères, chacun avec l'ensemble de ses tags (pas d'arbre,
#   comme dans Tk) ; dump rend les textes et les bascules tagon / tagoff dans
#   l'ordre du texte, au format de Tk ({clé valeur index} ...), avec la fin de
#   ligne finale que Tk ajoute.

namespace eval fauxtext {}

proc fauxtext::creer {w} {
    namespace eval ::fauxtext::$w {
	variable car {}		;# les caractères
	variable tags {}	;# pour chacun, la liste de ses tags
	variable ordre {}	;# les tags, dans l'ordre de création
	variable liaisons [dict create]
    }
    proc ::$w {args} "fauxtext::Cmd $w {*}\$args"
    return $w
}

proc fauxtext::Cmd {w op args} {
    upvar #0 ::fauxtext::${w}::car car ::fauxtext::${w}::tags tags \
	::fauxtext::${w}::ordre ordre ::fauxtext::${w}::liaisons liaisons
    switch -- $op {
	insert {
	    lassign $args index texte tl
	    if {$index ne "end"} {error "fauxtext: insert end seulement"}
	    foreach t $tl {
		if {$t ni $ordre} {lappend ordre $t}
	    }
	    foreach c [split $texte ""] {
		lappend car $c
		lappend tags $tl
	    }
	}
	get {
	    return [join $car ""]
	}
	configure {}
	tag {
	    set args [lassign $args sous]
	    switch -- $sous {
		names {
		    return $ordre
		}
		configure {
		    set t [lindex $args 0]
		    if {$t ni $ordre} {lappend ordre $t}
		}
		bind {
		    lassign $args t seq script
		    if {[llength $args] == 2} {
			return [expr {[dict exists $liaisons $t,$seq] ? [dict get $liaisons $t,$seq] : ""}]
		    }
		    dict set liaisons $t,$seq $script
		}
		add - remove {
		    lassign $args t i1 i2
		    if {$t ni $ordre} {lappend ordre $t}
		    set a [Pos $car $i1]
		    set b [Pos $car $i2]
		    for {set i $a} {$i < $b} {incr i} {
			set l [lindex $tags $i]
			if {$sous eq "add" && $t ni $l} {
			    lappend l $t
			} elseif {$sous eq "remove"} {
			    set l [lsearch -all -inline -exact -not $l $t]
			}
			lset tags $i $l
		    }
		}
		default {error "fauxtext: tag $sous"}
	    }
	}
	dump {
	    return [Dump $car $tags $ordre]
	}
	default {error "fauxtext: $op"}
    }
}

# Index Tk (ligne.colonne, ou end) -> position.
proc fauxtext::Pos {car index} {
    if {$index eq "end"} {
	return [llength $car]
    }
    if {[regexp {^(\S+) \+ (\d+) chars$} $index -> base n]} {
	return [expr {[Pos $car $base] + $n}]
    }
    lassign [split $index .] ligne col
    set l 1
    set i 0
    while {$l < $ligne && $i < [llength $car]} {
	if {[lindex $car $i] eq "\n"} {incr l}
	incr i
    }
    return [expr {$i + $col}]
}
proc fauxtext::Index {car pos} {
    set l 1
    set c 0
    for {set i 0} {$i < $pos} {incr i} {
	if {[lindex $car $i] eq "\n"} {
	    incr l
	    set c 0
	} else {
	    incr c
	}
    }
    return $l.$c
}

proc fauxtext::Dump {car tags ordre} {
    lappend car \n
    lappend tags {}
    set res {}
    set avant {}
    set morceau ""
    set debut 0
    set n [llength $car]
    for {set i 0} {$i <= $n} {incr i} {
	set ici [expr {$i < $n ? [lindex $tags $i] : {}}]
	set change [expr {[lsort $ici] ne [lsort $avant]}]
	if {($change || $i == $n) && $morceau ne ""} {
	    lappend res text $morceau [Index $car $debut]
	    set morceau ""
	}
	if {$change} {
	    # Tk : les bascules d'une même position, dans l'ordre des tags
	    foreach t $ordre {
		if {$t in $avant && $t ni $ici} {
		    lappend res tagoff $t [Index $car $i]
		}
	    }
	    foreach t $ordre {
		if {$t in $ici && $t ni $avant} {
		    lappend res tagon $t [Index $car $i]
		}
	    }
	    set avant $ici
	}
	if {$i < $n} {
	    if {$morceau eq ""} {set debut $i}
	    append morceau [lindex $car $i]
	    # Tk coupe les textes en fin de ligne
	    if {[lindex $car $i] eq "\n"} {
		lappend res text $morceau [Index $car $debut]
		set morceau ""
	    }
	}
    }
    return $res
}
