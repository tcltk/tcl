# v18m : la boucle for comptée. for {set i A} {$i OP B} {incr i ?K?} corps,
# OP < <= > >=, B un entier écrit, $n ou [llength $L], K un entier écrit
# du bon signe, un corps vectorisable qui n'écrit ni i ni la borne : la
# compilation essaie d'abord ::tcl::unsupported::vecfor, qui fait la boucle
# comme foreach i [lseq …] et laisse i à sa valeur de sortie. Chaque cas est
# comparé à la boucle ordinaire (TCL_TYPE_NOVECLOOP) : mêmes variables,
# même résultat, même erreur. Avec la TIP 759, le départ et le pas
# s'écrivent aussi en expressions : (i = A) et (i = $i + K), (i = $i - K),
# (i = K + $i).
type def point {{double}x; {double}y}
type def {-compact}polyc list.point
type def {-compact}ld list.double

proc essai {nom params init boucle args} {
    set corps "[join $init {; }]; $boucle; set r {}; foreach v \[lsort \[info locals\]\] {if {\$v ni {$params}} {lappend r \$v \[set \$v\]}}; return \$r"
    proc p $params $corps
    ::tcl::unsupported::mapreport clear
    ::tcl::unsupported::mapreport on
    set r1 [list [catch {p {*}$args} m] $m]
    ::tcl::unsupported::mapreport off
    set v ordinaire
    dict for {lieu st} [::tcl::unsupported::mapreport get] {
	foreach k [dict keys $st] {
	    if {[string match "program *" $k]} {set v [lindex $k 1]}
	    if {$k eq "vectorized simple"} {set v simple}
	}
    }
    set ::env(TCL_TYPE_NOVECLOOP) 1
    set r2 [list [catch {p {*}$args} m] $m]
    unset ::env(TCL_TYPE_NOVECLOOP)
    puts [format "  %-36s %s %-8s %s" $nom [expr {$r1 eq $r2 ? "=" : "ÉCART"}] $v [string range $r1 0 70]]
    if {$r1 ne $r2} {puts "    vecfor   : $r1\n    ordinaire: $r2"}
}

set D [type cast ld [lmap k [lseq 300] {expr {($k*37 % 101) - 50.5}}]]
set P [type cast polyc [lmap k [lseq 300] {list [expr {$k*0.5}] [expr {300 - $k}]}]]
set n 300

puts "== formes"
essai "< \$n" {D n} {{set s 0.0}} {for {set i 0} {$i < $n} {incr i} {set s [expr {$s + [lindex $D $i]*2.0}]}} $D $n
essai "<= \$m, pas 3" {D} {{set s 0.0} {set m 299}} {for {set i 1} {$i <= $m} {incr i 3} {set s [expr {$s + [lindex $D $i]}]}} $D
essai "< \[llength \$D\], pas 2" {D} {{set s 0.0}} {for {set i 0} {$i < [llength $D]} {incr i 2} {set s [expr {$s + [lindex $D $i]}]}} $D
essai ">= 0, pas -1" {D} {{set s 0.0}} {for {set i 299} {$i >= 0} {incr i -1} {set s [expr {$s*0.5 + [lindex $D $i]}]}} $D
essai "> 10, pas -7" {D} {{set c 0}} {for {set i 299} {$i > 10} {incr i -7} {if {[lindex $D $i] > 0} {incr c}}} $D
essai "borne écrite, 200" {D} {{set s 0}} {for {set i 0} {$i < 200} {incr i} {set s [expr {$s + $i*$i}]}} $D
essai "champs d'un point" {P} {{set s 0.0}} {for {set i 0} {$i < [llength $P]} {incr i} {set s [expr {$s + [lindex $P $i 0]*[lindex $P $i 1]}]}} $P
essai "départ par variable" {D n} {{set a 17} {set s 0.0}} {for {set i $a} {$i < $n} {incr i} {set s [expr {$s + [lindex $D $i]}]}} $D $n
essai "aucun tour" {D n} {{set s 0.0}} {for {set i 400} {$i < $n} {incr i} {set s [expr {$s + 1.0}]}} $D $n
essai "peu de tours (5)" {D} {{set s 0.0} {set m 5}} {for {set i 0} {$i < $m} {incr i} {set s [expr {$s + [lindex $D $i]}]}} $D
essai "boucle du haut (5 tours écrits)" {D} {{set s 0.0}} {for {set i 0} {$i < 5} {incr i} {set s [expr {$s + [lindex $D $i]}]}} $D

puts "== TIP 759 : départ et pas en expressions"
essai "(i = 0) … (i = \$i + 1)" {D} {{set s 0.0}} {for {(i = 0)} {$i < [llength $D]} {(i = $i + 1)} {set s [expr {$s + [lindex $D $i]}]}} $D
essai "(i = 299) … (i = \$i - 3)" {D} {{set s 0.0}} {for {(i = 299)} {$i >= 0} {(i = $i - 3)} {set s [expr {$s + [lindex $D $i]}]}} $D
essai "( i = 2 + \$i ), espaces" {D} {{set s 0.0}} {for {(i = 0)} {$i < 300} {( i = 2 + $i )} {set s [expr {$s + [lindex $D $i]}]}} $D
essai "(i = 0), 5 tours écrits" {D} {{set s 0.0}} {for {(i = 0)} {$i < 5} {(i = $i + 1)} {set s [expr {$s + [lindex $D $i]}]}} $D
essai "(i = 0.5) : départ flottant" {D} {{set s 0.0}} {for {(i = 0.5)} {$i < 200} {(i = $i + 1)} {set s [expr {$s + $i}]}} $D
essai "départ vide (for {} …)" {D n} {{set s 0.0} {set i 3}} {for {} {$i < $n} {incr i} {set s [expr {$s + [lindex $D $i]}]}} $D $n
essai "départ d'une autre forme" {D n} {{set s 0.0}} {for {set i [expr {1+2}]} {$i < $n} {incr i} {set s [expr {$s + [lindex $D $i]}]}} $D $n
essai "(i = \$i * 2) : pas multiplicatif" {D} {{set s 0}} {for {(i = 1)} {$i < 300} {(i = $i * 2)} {set s [expr {$s + $i}]}} $D

puts "== refusées ou rendues à la boucle ordinaire"
essai "le corps écrit i" {D n} {{set s 0}} {for {set i 0} {$i < $n} {incr i} {set s [expr {$s + $i}]; set i [expr {$i + 1}]}} $D $n
essai "le corps écrit la borne" {D} {{set s 0} {set m 100}} {for {set i 0} {$i < $m} {incr i} {set s [expr {$s + $i}]; set m [expr {$m - 1}]}} $D
essai "pas à rebours" {D n} {{set s 0}} {for {set i 0} {$i < 50} {incr i -1} {set s [expr {$s + 1}]; if {$s > 100} break}} $D $n
essai "départ flottant" {D n} {{set s 0}} {for {set i 0.5} {$i < $n} {incr i} {set s [expr {$s + 1}]}} $D $n
essai "borne flottante" {D} {{set s 0} {set m 100.5}} {for {set i 0} {$i < $m} {incr i} {set s [expr {$s + $i}]}} $D
essai "borne calculée (\$n-1)" {D n} {{set s 0.0}} {for {set i 0} {$i <= $n-1} {incr i} {set s [expr {$s + [lindex $D $i]}]}} $D $n
essai "près de la borne des entiers" {D} {{set s 0} {set m 9223372036854775802}} {for {set i 9223372036854775700} {$i < $m} {incr i 3} {set s [expr {$s + 1}]}} $D
essai "division par zéro dans le corps" {D n} {{set s 0.0}} {for {set i 0} {$i < $n} {incr i} {set s [expr {$s + 1.0/($i - 150)}]}} $D $n
essai "variable de borne absente" {D} {{set s 0}} {for {set i 0} {$i < $absente} {incr i} {set s [expr {$s + $i}]}} $D

puts "== limites de l'interpréteur (la boucle ordinaire, qui les compte)"
foreach {nom boucle} {
    for   {for {set x 0} {$x < 1000000} {incr x} {set s [expr {$s + $x}]}}
    foreach {foreach x [lseq 1000000] {set s [expr {$s + $x*0.5}]}}
} {
    set i [interp create]
    $i eval [list proc f {} "set s 0; $boucle; set s"]
    $i limit command -value 1000
    puts "  $nom, limite de 1000 commandes : [catch {$i eval f} m] $m"
    interp delete $i
}
