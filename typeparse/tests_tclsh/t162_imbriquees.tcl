# v18m : les boucles imbriquées. Un lmap dont le corps est
#   set s DÉPART ; foreach x $L1 ?y $L2? {corps pur} ; set s
# (L1, L2 : la variable de la boucle extérieure, ou une liste fixe) fait
# chaque pli intérieur en doubles, sans interprète ni objet par tour : le
# produit de matrices lmap ra $A {lmap cb $T {…}}. Chaque cas est comparé
# dans trois réglages : par défaut, TCL_TYPE_NONEST (chaque pli intérieur
# seul) et TCL_TYPE_NOVECLOOP (la boucle ordinaire) : même résultat, mêmes
# variables à la fin, même erreur. Et une régression : un lappend dans un
# corps de foreach passait pour vectorisable (la longueur de la liste des
# collectes était lue sur son texte, absent) et laissait la liste vide.
type def {-compact}mat9 list.list(9).double

proc essai {nom params corps args} {
    proc p $params "set r \[$corps\]; set v {}; foreach x \[lsort \[info locals\]\] {if {\$x ni {$params r v}} {lappend v \$x \[set \$x\]}}; list \$r \$v"
    set res {}
    foreach reglage {{} TCL_TYPE_NONEST TCL_TYPE_NOVECLOOP} {
	if {$reglage ne {}} {set ::env($reglage) 1}
	::tcl::unsupported::mapreport clear
	::tcl::unsupported::mapreport on
	set r [list [catch {p {*}$args} m] $m]
	::tcl::unsupported::mapreport off
	set voie ordinaire
	dict for {lieu st} [::tcl::unsupported::mapreport get] {
	    if {[dict exists $st {pass nest}]} {set voie imbriquée}
	}
	if {$reglage ne {}} {unset ::env($reglage)}
	lappend res $r $voie
    }
    lassign $res r0 v0 r1 v1 r2 v2
    set ok [expr {$r0 eq $r1 && $r0 eq $r2}]
    puts [format "  %-40s %s  %s" $nom [expr {$ok ? "=" : "ÉCART"}] $v0]
    if {!$ok} {puts "    $r0\n    $r1\n    $r2"}
}

proc mat {n m {d 0}} {
    set M {}
    for {set i 0} {$i < $n} {incr i} {
	set r {}
	for {set j 0} {$j < $m} {incr j} {lappend r [expr {(($i*7 + $j*3 + $d) % 11 - 5.0) / 4.0}]}
	lappend M $r
    }
    set M
}
proc transpose {B} {
    set T {}
    for {set j 0} {$j < [llength [lindex $B 0]]} {incr j} {lappend T [lmap r $B {lindex $r $j}]}
    set T
}

set A [mat 12 9]; set B [mat 9 7 2]; set T [transpose $B]
set ra [lindex $A 3]
puts "== formes"
essai "produit de matrices (ligne par ligne)" {A T} {lmap ra $A {lmap cb $T {set s 0.0; foreach x $ra y $cb {set s [expr {$s + $x*$y}]}; set s}}} $A $T
essai "une ligne × la transposée" {ra T} {lmap cb $T {set s 0.0; foreach x $ra y $cb {set s [expr {$s + $x*$y}]}; set s}} $ra $T
essai "norme de chaque ligne" {A} {lmap r $A {set s 0.0; foreach x $r {set s [expr {$s + $x*$x}]}; set s}} $A
essai "deux départs, deux cumuls" {A} {lmap r $A {set s 0.0; set t 1.0; foreach x $r {set s [expr {$s + $x}]; set t [expr {$t * 1.1}]}; set t}} $A
essai "départ par variable, valeur fixe lue" {A} {set z 2.5; set k 0.5; lmap r $A {set s $z; foreach x $r {set s [expr {$s + $k*$x}]}; set s}} $A
essai "matrice en cases" {A T} {set A [type cast mat9 $A]; set T [type cast mat9 $T]; lmap ra $A {lmap cb $T {set s 0.0; foreach x $ra y $cb {set s [expr {$s + $x*$y}]}; set s}}} $A $T
essai "s = \$x (valeur gardée telle quelle)" {A} {lmap r $A {set s 0.0; foreach x $r {set s $x}; set s}} $A
# 4×4 : transformations affines de l'espace (coordonnées homogènes)
set Rz {{0.0 -1.0 0.0 0.0} {1.0 0.0 0.0 0.0} {0.0 0.0 1.0 0.0} {0.0 0.0 0.0 1.0}}
set Tr {{1.0 0.0 0.0 2.0} {0.0 1.0 0.0 -1.5} {0.0 0.0 1.0 0.25} {0.0 0.0 0.0 1.0}}
essai "4×4 : translation ∘ rotation" {A T} {lmap ra $A {lmap cb $T {set s 0.0; foreach x $ra y $cb {set s [expr {$s + $x*$y}]}; set s}}} $Tr [transpose $Rz]
essai "4×4 appliquée à un point" {M p} {lmap row $M {set s 0.0; foreach a $row x $p {set s [expr {$s + $a*$x}]}; set s}} $Tr {1.0 2.0 3.0 1.0}
essai "3×3 (sous le seuil)" {A T} {lmap ra $A {lmap cb $T {set s 0.0; foreach x $ra y $cb {set s [expr {$s + $x*$y}]}; set s}}} {{1.0 2.0 3.0} {4.0 5.0 6.0} {7.0 8.0 9.0}} {{1.0 0.0 2.0} {0.0 1.0 0.0} {3.0 0.0 1.0}}
puts "== refusées ou rendues"
essai "entiers" {} {lmap r {{1 2 3 4 5 6 7 8} {1 2 3 4 5 6 7 8} {1 2 3 4 5 6 7 8} {1 2 3 4 5 6 7 8} {1 2 3 4 5 6 7 8}} {set s 0; foreach x $r {set s [expr {$s + $x}]}; set s}}
essai "départ entier (set s 0)" {A} {lmap r $A {set s 0; foreach x $r {set s [expr {$s + $x}]}; set s}} $A
essai "longueurs diverses" {A} {lmap r $A {set s 0.0; foreach x $r y [lindex $A 0] {set s [expr {$s + $x}]}; set s}} $A
essai "lignes de longueurs diverses" {} {set M [list {1.0 2.0 3.0 4.0} {1.0 2.0 3.0} {1.0 2.0 3.0 4.0} {1.0 2.0 3.0 4.0} {1.0 2.0 3.0 4.0} {1.0 2.0 3.0 4.0} {1.0 2.0 3.0 4.0} {1.0 2.0 3.0 4.0} {1.0 2.0 3.0 4.0}]; lmap r $M {set s 0.0; foreach x $r {set s [expr {$s + $x}]}; set s}}
essai "division par zéro" {A} {lmap r $A {set s 0.0; foreach x $r {set s [expr {$s + 1.0/($x - 0.25)}]}; set s}} $A
essai "trace sur s" {A} {trace add variable s write {apply {args {}}}; lmap r $A {set s 0.0; foreach x $r {set s [expr {$s + $x}]}; set s}} $A
essai "la ligne lue comme un nombre" {A} {lmap r $A {set s 0.0; foreach x $r {set s [expr {$s + $x*$r}]}; set s}} $A

puts "== régression : lappend dans un corps de foreach"
proc la {} {set i 2; set r {}; foreach j [lseq 32] {lappend r [expr {($i*7 + $j*3) % 11 - 5.0}]}; lrange $r 0 4}
proc lb {} {set r {}; for {set j 0} {$j < 32} {incr j} {lappend r [expr {$j*0.5}]}; lrange $r 0 4}
puts "  [la] | [lb]"
