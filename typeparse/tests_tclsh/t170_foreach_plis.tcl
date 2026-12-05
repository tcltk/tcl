# t170 (v18n) : foreach et ses plis. Le corps (une expression TIP 759) est
# une suite d'instructions ; s = $s + E, $s * E, min($s, E), max($s, E) (et
# leurs miroirs) sont des plis : les E sont calculés par le graphe, par
# blocs, puis les plis appliqués dans l'ordre des éléments (même résultat
# au bit près). Toujours ce que donne la boucle ordinaire
# (TCL_TYPE_NOVECLOOP), variables après comprises ; ::tcl::unsupported::
# veclast dit quelle voie a fait la boucle.
type def {-compact}v3 list(3).double
type def v3s list.v3
proc {double}dot {{v3}a; {v3}b} {( (p,q,s) = $a; (t,w,z) = $b; $p*$t + $q*$w + $s*$z )}
proc {v3}cross {{v3}a; {v3}b} {( (p,q,s) = $a; (t,w,z) = $b; ($q*$z - $s*$w, $s*$t - $p*$z, $p*$w - $q*$t) )}
expr {srand(170)}
proc alea {} {expr {round((rand() - 0.5) * 2000) / 1000.0}}
set U {}; set V {}
for {set i 0} {$i < 60} {incr i} {
    lappend U [list [alea] [alea] [alea]]; lappend V [list [alea] [alea] [alea]]
}
set {v3s}UT {*}$U; set {v3s}VT {*}$V
proc apres {} {
    uplevel 1 {lmap _n {s m t a} {expr {[info exists $_n] ? [list [set $_n] [type get [set $_n]]] : "-"}}}
}
proc essai {nom init body} {
    global UT VT U
    set out {}
    foreach mode {graphe ordinaire} {
	if {$mode eq "ordinaire"} {set ::env(TCL_TYPE_NOVECLOOP) 1}
	unset -nocomplain s m t a u v
	eval $init
	::tcl::unsupported::veclast
	if {[catch {foreach u $UT v $VT $body} r]} {set r "ERR $r"}
	set lane [::tcl::unsupported::veclast]
	lappend out [list $r [apres] $u [type get $u]]
	if {$mode eq "graphe"} {set l $lane}
	unset -nocomplain ::env(TCL_TYPE_NOVECLOOP)
    }
    puts [format "%-24s %-6s %s %s" $nom [expr {$l eq "" ? "-" : $l}] \
	[expr {[lindex $out 0] eq [lindex $out 1] ? "=" : "ÉCART\n   [lindex $out 0]\n   [lindex $out 1]"}] \
	[lindex $out 0 1]]
}
proc p1 {} {essai "somme" {set s 0.0} {( s = $s + [dot $u $v] )}}
p1
proc p2 {} {essai "somme, s entier" {set s 0} {( s = $s + [dot $u $v] )}}
p2
proc p3 {} {essai "miroir E + \$s" {set s 1.5} {( s = [dot $u $v] * 2 + $s )}}
p3
proc p4 {} {essai "produit" {set s 1.0} {( s = $s * (1.0 + [dot $u $v] / 100) )}}
p4
proc p5 {} {essai "min et somme" {set s 0.0; set m 1e9} {( t = [dot $u $v]; s = $s + $t; m = min($m, $t * 2) )}}
p5
proc p6 {} {essai "min : l'origine reste" {set m -1e9} {( m = min($m, [dot $u $v] * 1.0) )}}
p6
proc p7 {} {essai "max(E, \$m)" {set m -1e9} {( m = max([dot $u $v] + 0.0, $m) )}}
p7
proc p8 {} {essai "motif et pli" {set s 0.0} {( (a, b, c) = [cross $u $v]; s = $s + $a * $b )}}
p8
proc p9 {} {essai "état typé (adopté)" {set s [dot [lindex $::UT 0] [lindex $::VT 0]]} {( s = $s + [dot $u $v] )}}
p9
proc p10 {} {essai "fin : expression" {set s 0.0} {( s = $s + [dot $u $v]; [dot $u $u] * 2 )}}
p10
# les refus : la boucle ordinaire (ou une autre voie), même résultat
proc q1 {} {essai "état lu ailleurs" {set s 0.0} {( s = $s + [dot $u $v]; t = $s * 2 )}}
q1
proc q2 {} {essai "état absent" {} {( s = $s + [dot $u $v] )}}
q2
proc q3 {} {essai "état non numérique" {set s abc} {( s = $s + [dot $u $v] )}}
q3
proc q4 {} {essai "état à contrat" {set {double}s 0.0} {( s = $s + [dot $u $v] )}}
q4
proc q5 {} {essai "min d'un appel" {set m 1e9} {( m = min($m, [dot $u $v]) )}}
q5
proc q6 {} {essai "soustraction" {set s 0.0} {( s = $s - [dot $u $v] )}}
q6
proc q7 {} {essai "deux plis de s" {set s 0.0} {( s = $s + [dot $u $v]; s = $s + 1.0 )}}
q7
proc q8 {} {essai "débordement" {set s 1e300} {( s = $s * (1e10 + [dot $u $v]) )}}
q8
