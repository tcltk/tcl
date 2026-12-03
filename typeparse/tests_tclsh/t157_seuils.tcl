# v18m : les seuils de la vectorisation. La commande compilée vecloop ne
# coupait qu'à 16 éléments, si bien que les seuils plus bas des voies (4 pour
# une lecture par indice sur liste typée, 10 pour une liste non typée ou des
# champs d'objets) ne servaient pas ; elle coupe maintenant au plus petit (4),
# et chaque voie décide : la voie simple dès 8 éléments (VEC_MIN_SIMPLE), son
# coût fixe réduit (programme gardé par texte, copies des listes de noms
# gardées, petits tableaux sur la pile). Les résultats ne changent pas.
type def point {{double}x; {double}y}
type def poly list.point {-compact}polyc

proc dot {a b} {set s 0.0; foreach x $a y $b {set s [expr {$s + $x*$y}]}; set s}
proc sq {L} {lmap x $L {expr {$x*2.0 + 1}}}
proc idx {L} {set s 0.0; foreach i [lseq [llength $L]] {set s [expr {$s + [lindex $L $i]*2}]}; set s}
proc champs {P} {set s 0.0; foreach a $P {set s [expr {$s + $a(x)*$a(y)}]}; set s}

proc voie {cmd} {
    ::tcl::unsupported::mapreport clear
    ::tcl::unsupported::mapreport on
    set r [uplevel 1 $cmd]
    ::tcl::unsupported::mapreport off
    set v ordinaire
    foreach {lieu d} [::tcl::unsupported::mapreport get] {
	if {[dict exists $d {vectorized simple}]} {set v simple}
	if {[dict exists $d {vectorized complex}]} {set v complexe}
    }
    list $r $v
}

proc essai {nom cmd} {
    lassign [uplevel 1 [list voie $cmd]] r1 v
    set ::env(TCL_TYPE_NOVECLOOP) 1
    set r2 [uplevel 1 $cmd]
    unset ::env(TCL_TYPE_NOVECLOOP)
    puts [format "  %-22s %-9s %s" $nom $v [expr {$r1 eq $r2 ? "=" : "ÉCART $r1 / $r2"}]]
}

expr {srand(157)}
foreach N {3 4 7 8 9 10 15 16} {
    set a [lmap k [lseq $N] {expr {round(rand()*1000)/8.0}}]
    set b [lmap k [lseq $N] {expr {round(rand()*1000)/8.0}}]
    set pts [lmap x $a y $b {list $x $y}]
    set T [type cast list.double $a]
    set P [type cast poly $pts]
    set C [type cast polyc $pts]
    puts "== N = $N"
    essai "dot (simple)" {dot $a $b}
    essai "lmap (simple)" {sq $a}
    essai "indice, typée" {idx $T}
    essai "indice, non typée" {idx $a}
    essai "champs, objets" {champs $P}
    essai "champs, cases" {champs $C}
}

# le programme gardé : un même texte, des valeurs fixes qui changent
proc lin {L k} {lmap x $L {expr {$x*$k + 1}}}
set L [lseq 10]
puts "== programme gardé"
puts "  [lin $L 2]"
puts "  [lin $L 0.5]"
puts "  [lin $L 3]"
# une erreur à la lecture, puis le même texte : même message
proc bad {L} {lmap x $L {expr {$x + $nope}}}
catch {bad $L} m1; catch {bad $L} m2
puts "  [expr {$m1 eq $m2}] $m1"
