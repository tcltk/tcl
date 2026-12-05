# t169 (v18n) : la vectorisation du graphe d'un corps de lmap. Le corps (une
# expression, ou une seule commande) devient un graphe en ligne droite :
# procédures typées développées, partage, plusieurs listes, valeurs lues une
# fois ; calculé par blocs. Toujours le résultat de la boucle ordinaire
# (TCL_TYPE_NOVECLOOP), types des éléments compris ; ::tcl::unsupported::
# veclast dit quelle voie a fait la boucle.
type def {-compact}v3 list(3).double
type def {-compact}mat3 list(3).list(3).double
type def v3s list.v3
type def mat3s list.mat3
proc {v3}add {{v3}a; {v3}b} {( (p,q,s) = $a; (t,w,z) = $b; ($p + $t, $q + $w, $s + $z) )}
proc {double}dot {{v3}a; {v3}b} {( (p,q,s) = $a; (t,w,z) = $b; $p*$t + $q*$w + $s*$z )}
proc {v3}cross {{v3}a; {v3}b} {( (p,q,s) = $a; (t,w,z) = $b; ($q*$z - $s*$w, $s*$t - $p*$z, $p*$w - $q*$t) )}
proc {double}inv {{double}x} {( 1.0 / $x )}
proc {v3}row {{mat3}m} {( (r0, r1, r2) = $m; $r1 )}
proc plain {a b} {expr {$a + $b}}
expr {srand(169)}
proc alea {} {expr {round((rand() - 0.5) * 2000) / 1000.0}}
set U {}; set V {}; set W {}; set X {}; set M {}
for {set i 0} {$i < 50} {incr i} {
    lappend U [list [alea] [alea] [alea]]; lappend V [list [alea] [alea] [alea]]
    lappend W [list [alea] [alea] [alea]]; lappend X [expr {[alea] + 3.0}]
    lappend M [list [list [alea] [alea] [alea]] [list [alea] [alea] [alea]] [list [alea] [alea] [alea]]]
}
set {v3s}UT {*}$U; set {v3s}VT {*}$V; set {v3s}WT {*}$W; set {mat3s}MT {*}$M
proc essai {nom body args} {
    global UT VT WT X MT U
    set k 2.5
    unset -nocomplain u v w x m
    foreach {_n _v} $args {set $_n $_v}
    ::tcl::unsupported::veclast
    if {[catch $body r]} {set r "ERR $r"}
    set lane [::tcl::unsupported::veclast]
    set after [list [info exists u] [expr {[info exists u] ? [string equal $u [lindex $UT end]] : 0}]]
    set ty [expr {[string match ERR* $r] ? "" : [lsort -unique [lmap e $r {type get $e}]]}]
    unset -nocomplain u v w x m
    foreach {_n _v} $args {set $_n $_v}
    set ::env(TCL_TYPE_NOVECLOOP) 1
    if {[catch $body o]} {set o "ERR $o"}
    unset ::env(TCL_TYPE_NOVECLOOP)
    set to [expr {[string match ERR* $o] ? "" : [lsort -unique [lmap e $o {type get $e}]]}]
    puts [format "%-28s %-8s %s types {%s} u {%s}" $nom [expr {$lane eq "" ? "-" : $lane}] \
	[expr {$r eq $o && $ty eq $to ? "=" : "ÉCART\n   $r\n   $o"}] $ty $after]
    if {[string match ERR* $r]} {puts "    $r"}
}
proc p1 {} {essai "dot(cross, w) * k" {lmap u $UT v $VT w $WT {( [dot [cross $u $v] $w] * $k )}}}
p1
proc p2 {} {essai "partage" {lmap u $UT v $VT {( [dot $u $v] + [dot $v $u] * [dot $u $u] )}}}
p2
proc p3 {} {essai "commande" {lmap u $UT v $VT {cross $u $v}}}
p3
proc p4 {} {essai "expression d'un appel" {lmap u $UT v $VT {( [add [cross $u $v] $u] )}}}
p4
proc p5 {} {essai "liste de flottants" {lmap u $UT x $X {( [dot $u $u] / $x )}}}
p5
proc p6 {} {essai "valeur typée fixe" {lmap u $UT {( [dot $u $w] )}} w [type {v3}{1.0 2.0 3.0}]}
p6
proc p7 {} {essai "matrices" {lmap m $MT u $UT {( [dot [row $m] $u] )}}}
p7
proc p8 {} {essai "chemin \$u(0)" {lmap u $UT v $VT {( [dot $u $v] + $u(0) )}}}
p8
# les refus : la boucle ordinaire (ou une autre voie), même résultat
proc q1 {} {essai "listes ordinaires" {lmap u $U v $VT {( [dot $u $v] )}}}
q1
proc q2 {} {essai "k entier" {lmap u $UT v $VT {( [dot $u $v] * $k )}} k 3}
q2
proc q3 {} {essai "instructions" {lmap u $UT v $VT {( s = [dot $u $v]; $s * 2 )}}}
q3
proc q4 {} {essai "opérande rendu" {lmap u $UT v $VT {( max([dot $u $v], 0.5) )}}}
q4
proc q5 {} {essai "procédure non typée" {lmap u $UT v $VT {( [plain [dot $u $v] 1] )}}}
q5
proc q6 {} {essai "division par zéro" {lmap u $UT x [lreplace $X 7 7 0.0] {( [dot $u $u] * [inv $x] )}}}
q6
proc q7 {} {essai "longueurs diverses" {lmap u $UT v [lrange $VT 0 end-1] {( [dot $u $v] )}}}
q7
proc q8 {} {essai "trace" {trace add variable u write {apply {args {}}}; lmap u $UT v $VT {( [dot $u $v] )}}}
q8
# v18n : des instructions dans le corps ; les noms affectés valent, après la
# boucle, ce que le dernier tour leur a donné (le corps est exécuté une fois
# sur le dernier élément)
proc s1 {} {
    set out {}
    foreach mode {graphe ordinaire} {
	if {$mode eq "ordinaire"} {set ::env(TCL_TYPE_NOVECLOOP) 1}
	unset -nocomplain s a b c d
	::tcl::unsupported::veclast
	set r1 [lmap u $::UT v $::VT {( s = [dot $u $v]; $s * $s + $s )}]
	set l1 [::tcl::unsupported::veclast]
	set r2 [lmap u $::UT v $::VT {( (a,b,c) = $u; d = [cross $u $v]; [dot $d $v] + $a*$b - $c )}]
	set l2 [::tcl::unsupported::veclast]
	set r3 [lmap u $::UT v $::VT {( s = [add $u $v]; $s )}]
	set l3 [::tcl::unsupported::veclast]
	lappend out [list $r1 $r2 $r3 $s [type get $s] $a $b $c $d [type get $d] [lmap e $r3 {type get $e}]]
	puts "instructions ($mode) : $l1 $l2 $l3 ; s = $s ([type get $s]), a b c = $a $b $c, d = $d ([type get $d])"
	unset -nocomplain ::env(TCL_TYPE_NOVECLOOP)
    }
    puts "instructions : [expr {[lindex $out 0] eq [lindex $out 1] ? "=" : "ÉCART"}]"
}
s1
proc s2 {} {essai "pli (lu avant)" {set s 0.0; lmap u $UT v $VT {( s = $s + [dot $u $v]; $s * 2 )}}}
s2
proc s3 {} {essai "affecte une var. de boucle" {lmap u $UT v $VT {( u = [add $u $v]; [dot $u $v] )}}}
s3
proc s4 {} {essai "variable typée" {set {double}s 1.0; lmap u $UT v $VT {( s = [dot $u $v]; $s * 2 )}}}
s4
# v18n : une boucle imbriquée, lmap p $P {lmap row $M {corps}} : le graphe du
# corps intérieur, chaque voie une paire (point, ligne) ; M lue une fois
type def {-compact}m3v list(3).v3
set {m3v}R {0.36 0.48 -0.8} {-0.8 0.6 0.0} {0.48 0.64 0.6}
set {v3s}Rs {0.36 0.48 -0.8} {-0.8 0.6 0.0} {0.48 0.64 0.6}
set Rl {{0.36 0.48 -0.8} {-0.8 0.6 0.0} {0.48 0.64 0.6}}
proc n1 {} {essai "imbriquée : dot" {lmap u $UT {lmap row $Rs {( [dot $row $u] )}}} Rs $::Rs}
n1
proc n2 {} {essai "imbriquée : arithmétique" {lmap u $UT {lmap row $Rs {( $row(0)*$u(0) + $row(1)*$u(1) + $row(2)*$u(2) )}}} Rs $::Rs}
n2
proc n3 {} {essai "imbriquée : en cases" {lmap u $UT {lmap row $R {( [dot $row $u] )}}} R $::R}
n3
proc n4 {} {essai "imbriquée : deux listes" {lmap u $UT {lmap row $Rs w $W3 {( [dot [cross $row $w] $u] )}}} Rs $::Rs W3 [lrange $::WT 0 2]}
n4
proc n5 {} {essai "imbriquée : instruction" {lmap u $UT {lmap row $Rs {( s = [dot $row $u]; $s * $s )}}} Rs $::Rs}
n5
proc n6 {} {essai "imbriquée : liste ordinaire" {lmap u $UT {lmap row $Rl {( [dot $row $u] )}}} Rl $::Rl}
n6
proc n7 {} {essai "imbriquée : dépend de u" {lmap u $UT {lmap c $u {( $c * 2.0 )}}}}
n7
# une procédure développée redéfinie : le graphe est refait
proc r1 {} {lmap u $::UT v $::VT {( [dot $u $v] * 2 )}}
set a [r1]; set la [::tcl::unsupported::veclast]
proc {double}dot {{v3}a; {v3}b} {( (p,q,s) = $a; (t,w,z) = $b; $p*$t )}
set b [r1]; set lb [::tcl::unsupported::veclast]
set ::env(TCL_TYPE_NOVECLOOP) 1; set c [r1]; unset ::env(TCL_TYPE_NOVECLOOP)
puts "redéfinie : $la $lb [expr {$a ne $b}] [expr {$b eq $c ? "=" : "ÉCART"}]"
