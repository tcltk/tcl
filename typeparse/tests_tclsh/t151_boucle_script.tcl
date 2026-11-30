# v18l, étape 3 : un foreach dont le corps est pur (scriptprofile) est
# exécuté en nombres bruts, élément par élément. Chaque cas est comparé à la
# boucle ordinaire (TCL_TYPE_NOSCRIPTLOOP=1) : variables, erreurs, valeurs
# finales des variables de boucle.
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} {set r "ERREUR $r"}
    puts [format "%-40s %s" $label $r]
}
type def mm int
type def pos int(($>=0))
proc essai {decl body X {Y {}}} {
    if {$Y eq ""} {set Y $X}
    set res {}
    foreach off {0 1} {
	if {$off} {set ::env(TCL_TYPE_NOSCRIPTLOOP) 1} else {unset -nocomplain ::env(TCL_TYPE_NOSCRIPTLOOP)}
	proc p {X Y} "$decl
	    set rc \[catch {foreach x \$X y \$Y {$body}} msg_\]
	    set out \[list \$rc \$msg_\]
	    foreach v {s t m n p z d c x y} {
		if {\[info exists \$v\]} {lappend out \$v \[set \$v\] \[type get \[set \$v\]\]}
	    }
	    set out"
	::tcl::unsupported::mapreport clear
	::tcl::unsupported::mapreport on
	lappend res [p $X $Y]
	set rep [::tcl::unsupported::mapreport get]
	::tcl::unsupported::mapreport off
	if {!$off} {set pass [expr {[regexp {vectorized complex} $rep] ? "complexe" : [regexp {vectorized simple} $rep] ? "simple" : "ordinaire"}]}
    }
    unset -nocomplain ::env(TCL_TYPE_NOSCRIPTLOOP)
    list $pass [expr {[lindex $res 0] eq [lindex $res 1] ? "= ordinaire" : "DIFFÉRENT"}] [lindex $res 0]
}
set L [lmap i [lseq 20] {expr {$i % 7 - 2}}]
set D [lmap i [lseq 20] {expr {$i * 0.5}}]
puts "== formes nouvelles"
t "expr {s = ...; m = max(...)}"    {essai {set s 0; set m 0} {expr {s = $s + $x*$x; m = max($m, $x)}} $L}
t "temporaire puis cumul"           {essai {set s 0} {set d [expr {$x - 1}]; set s [expr {$s + $d*$d}]} $L}
t "if/elseif/else, incr"            {essai {set p 0; set n 0; set z 0} {if {$x > 0} {incr p} elseif {$x < 0} {incr n} else {incr z}} $L}
t "if, deux affectations"           {essai {set s 0.0; set c 0} {if {$x > 1} {set s [expr {$s + sqrt($x)}]; incr c}} $D}
t "deux listes"                     {essai {set s 0} {(s = $s + $x*$y)} $L $D}
puts "== gardes : la boucle ordinaire reprend, même résultat"
t "incr d'un double"                {essai {set t 0} {incr t $x} $D}
t "division par zéro"               {essai {set s 0} {expr {s = $s + 1 / $x}} $L}
t "élément non numérique"           {essai {set s 0} {expr {s = $s + $x}} [lreplace $L 5 5 abc]}
t "écriture non canonique gardée"   {essai {set m 0} {expr {m = max($m, $x)}} [lreplace $L 5 5 03]}
t "variable absente"                {essai {} {expr {s = $s + $x}} $L}
t "variable tracée"                 {essai {set s 0; trace add variable s write {apply {args {}}}} {expr {s = $s + $x}} $L}
t "listes courtes"                  {essai {set s 0} {expr {s = $s + $x}} {1 2 3}}
puts "== accumulateurs typés"
t "{mm}s"                           {essai {set {mm}s 0} {expr {s = $s + $x; t = $s * 2}} $L}
t "{double}s noté"                  {essai {set {double}s [note set ok 0.0]} {expr {s = $s + $x}} $D}
t "{pos}s (prédicat) : ordinaire"   {essai {set {pos}s 100} {expr {s = $s + $x}} $L}
t "{int}s reçoit un double"         {essai {set {int}s 0} {expr {s = $s + $x}} $D}
puts "== le corps analysé une fois, revu si une commande change"
namespace eval ::q151 {
    proc run {L} { set n 0; foreach x $L { if {$x} {incr n} }; set n }
}
set L20 [lrepeat 20 1]
t "première fois"                   {::q151::run $L20}
t "deuxième fois (le cache)"        {::q151::run $L20}
proc ::q151::incr {args} { uplevel 1 [list set n 1000] }
t "incr redéfinie dans l'espace"    {::q151::run $L20}

puts "== au hasard"
expr {srand(151)}
proc r n {expr {int(rand()*$n)}}
proc pick l {lindex $l [r [llength $l]]}
proc ex {d} {
    if {$d <= 0} {return [pick {$x $y $s $t 1 2 0 2.5 -1}]}
    switch [r 6] {
	0 - 1 {return "[ex [expr {$d-1}]] [pick {+ - * / % < > == && ||}] [ex [expr {$d-1}]]"}
	2 {return "([ex [expr {$d-1}]])"}
	3 {return "[ex [expr {$d-1}]] ? [ex [expr {$d-1}]] : [ex [expr {$d-1}]]"}
	4 {return "[pick {abs sqrt floor int max}]([ex [expr {$d-1}]])"}
	5 {return "-[ex [expr {$d-1}]]"}
    }
}
proc cmd {d} {
    switch [r 6] {
	0 {return "set [pick {s t}] \[expr {[ex 2]}\]"}
	1 {return "incr [pick {s t}][pick {{} { $x} { 2}}]"}
	2 {return "expr {[pick {s t}] = [ex 2]}"}
	3 {if {$d > 0} {return "if {[ex 1]} {[cmd [expr {$d-1}]]} else {[cmd [expr {$d-1}]]}"}; return [cmd 0]}
	4 {return "set s \[expr {\$s + [ex 1]}\]"}
	5 {return "set [pick {s t}] [pick {{$x} {$y} 0}]"}
    }
}
set n 0; set comp 0; set bad 0
for {set i 0} {$i < 150} {incr i} {
    set body [join [lmap _ [lrepeat [expr {1 + [r 3]}] 0] {cmd 1}] "; "]
    set X {}; set Y {}
    for {set j 0} {$j < 18} {incr j} {
	lappend X [pick {1 2 3 0 -2 1.5 2.0 03 7 abc}]
	lappend Y [pick {1 2 0.5 5}]
    }
    set r [essai "set s [pick {0 1 2.0}]; set t [pick {0 3}]" $body $X $Y]
    incr n
    if {[lindex $r 0] eq "complexe"} {incr comp}
    if {[lindex $r 1] ne "= ordinaire"} {incr bad; puts "ÉCART : $body"}
}
puts "$n corps, $comp vectorisés (complexe), $bad écarts"
