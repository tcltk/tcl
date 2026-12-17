# Comparaison : liste Tcl, liste chaînée classique (tableaux), cellules-variables
# non typées, liste à pointeurs typée (plist), liste chaînée en valeur typée.
set dir [file dirname [file normalize [info script]]]
source $dir/pointeurs.tcl
source $dir/linklist.tcl
set N [lindex $argv 0]; if {$N eq ""} { set N 10000 }
set K 1000
proc us {script} { set t0 [clock microseconds]; uplevel 1 $script; expr {[clock microseconds]-$t0} }

# ---------- 1. liste Tcl
proc tl_build {n} { set l {}; for {set i 0} {$i < $n} {incr i} { lappend l [list k $i] }; return $l }
proc tl_walk {l} { set s 0; foreach d $l { incr s [lindex $d 1] }; return $s }
proc tl_ins {lv pos k} { upvar 1 $lv l; for {set j 0} {$j < $k} {incr j} { set l [linsert $l[set l {}] $pos [list k -1]] } }
proc tl_rem {lv pos k} { upvar 1 $lv l; for {set j 0} {$j < $k} {incr j} { set l [lreplace $l[set l {}] $pos $pos] } }
proc tl_idx {l pos k} { for {set j 0} {$j < $k} {incr j} { lindex $l $pos } }

# ---------- 2. classique : tableaux data() / next(), 0 = fin
namespace eval ::cl { variable data; variable next; variable seq 0; variable head 0 }
proc ::cl::reset {} { variable data; variable next; array unset data; array unset next; variable seq 0; variable head 0 }
proc ::cl::prepend {d} { variable data; variable next; variable seq; variable head
    set id [incr seq]; set data($id) $d; set next($id) $head; set head $id }
proc ::cl::insertAfter {c d} { variable data; variable next; variable seq
    set id [incr seq]; set data($id) $d; set next($id) $next($c); set next($c) $id }
proc ::cl::removeAfter {c} { variable data; variable next
    set q $next($c); set next($c) $next($q); unset data($q) next($q) }
proc ::cl::walk {} { variable data; variable next; variable head
    set s 0; for {set c $head} {$c != 0} {set c $next($c)} { incr s [lindex $data($c) 1] }; return $s }
proc ::cl::nth {pos} { variable next; variable head
    set c $head; for {set i 0} {$i < $pos} {incr i} { set c $next($c) }; return $c }

# ---------- 3. cellules-variables non typées : ::cv::cID = {data nom-suivant}
namespace eval ::cv { variable seq 0; variable head ::cv::FIN; variable FIN Fin }
proc ::cv::reset {} { foreach v [info vars ::cv::c*] { unset $v }; variable seq 0; variable head ::cv::FIN }
proc ::cv::prepend {d} { variable seq; variable head
    set n ::cv::c[incr seq]; set $n [list $d $head]; set head $n }
proc ::cv::insertAfter {c d} { variable seq; upvar 0 $c C
    set n ::cv::c[incr seq]; set $n [list $d [lindex $C 1]]; lset C 1 $n; return $n }
proc ::cv::removeAfter {c} { upvar 0 $c C; set q [lindex $C 1]; upvar 0 $q Q; lset C 1 [lindex $Q 1]; unset Q }
proc ::cv::walk {} { variable head
    set s 0; set n $head; while {[set v [set $n]] ne "Fin"} { incr s [lindex $v 0 1]; set n [lindex $v 1] }; return $s }
proc ::cv::nth {pos} { variable head; set n $head; for {set i 0} {$i < $pos} {incr i} { set n [lindex [set $n] 1] }; return $n }

# ---------- 4. pointeurs typés (plist) : marche et accès
proc pl_build {L n} { for {set i [expr {$n-1}]} {$i >= 0} {incr i -1} { plist prepend $L [list k $i] } }
proc pl_walk {L} { set s 0; plist walk $L d { incr s [lindex $d 1] }; return $s }
proc pl_walk2 {L} { set s 0; set v [set [plist first $L]]
    while {$v ne "Fin"} { incr s [lindex $v(cell.data) 1]; set v $v(cell.next) }; return $s }
proc vl_walk2 {H} { set s 0; set c $H(first)
    while {!(c is linkCell/fin)} { incr s [lindex $c(cell.data) 1]; set c $c(cell.next) }; return $s }
proc pl_nth {L pos} { set c [plist first $L]; for {set i 0} {$i < $pos} {incr i} { upvar 0 $c C; set c {&}C(cell.next) }; return $c }

# ---------- 5. valeur typée (linklist)
proc vl_build {n} { linklist new H; set l {}; for {set i 0} {$i < $n} {incr i} { lappend l [list k $i] }
    linklist prepend H {*}$l; return $H }

proc ligne {nom args} { puts [format "%-30s %12s %12s %12s %12s %12s" $nom {*}$args] }
proc f {us {div 1}} { format %.2f [expr {double($us)/$div}] }

puts "N = $N éléments, K = $K opérations au milieu ; temps en µs (par opération quand /op)"
ligne "" "liste Tcl" "classique" "cell.-var" "pointeurs" "valeur typée"

# construction
set t1 [us {set L1 [tl_build $N]}]
::cl::reset; set t2 [us {for {set i [expr {$N-1}]} {$i >= 0} {incr i -1} { ::cl::prepend [list k $i] }}]
::cv::reset; set t3 [us {for {set i [expr {$N-1}]} {$i >= 0} {incr i -1} { ::cv::prepend [list k $i] }}]
set P [plist new]; set t4 [us {pl_build $P $N}]
set t5 [us {set H [vl_build $N]}]
ligne "construction (total)" $t1 $t2 $t3 $t4 $t5
set items {}; for {set i 0} {$i < $N} {incr i} { lappend items [list k $i] }
set P2 [plist new]; set t4l [us {plist prepend $P2 {*}$items}]
set t5l [us {set v2 [type fold linkCell/cell next $items fin]}]
ligne "construction par lots" "" "" "" $t4l $t5l

# marche complète
set s1 [tl_walk $L1]; set s2 [::cl::walk]; set s3 [::cv::walk]; set s4 [pl_walk $P]
set s5 0; linklist walk $H d { incr s5 [lindex $d 1] }
if {[llength [lsort -unique [list $s1 $s2 $s3 $s4 $s5]]] != 1} { puts "SOMMES DIFFÉRENTES $s1 $s2 $s3 $s4 $s5" }
set t1 [us {tl_walk $L1}]; set t2 [us {::cl::walk}]; set t3 [us {::cv::walk}]; set t4 [us {pl_walk $P}]
set t5 [us {set s5 0; linklist walk $H d { incr s5 [lindex $d 1] }}]
ligne "marche (total)" $t1 $t2 $t3 $t4 $t5
set t4b [us {pl_walk2 $P}]; set t5b [us {vl_walk2 $H}]
ligne "marche en ligne (total)" "" "" "" $t4b $t5b
set t4c [us {type unfold [plist first $P] cell.next cell.data}]
set t5c [us {type unfold $H(first) cell.next cell.data}]
ligne "type unfold (total)" "" "" "" $t4c $t5c

# accès au milieu (lindex)
set m [expr {$N/2}]
set t1 [us {tl_idx $L1 $m 100}]
set t2 [us {for {set j 0} {$j < 100} {incr j} { ::cl::nth $m }}]
set t3 [us {for {set j 0} {$j < 100} {incr j} { ::cv::nth $m }}]
set t4 [us {for {set j 0} {$j < 100} {incr j} { pl_nth $P $m }}]
set t5 [us {for {set j 0} {$j < 100} {incr j} { linklist lindex $H $m }}]
ligne "lindex au milieu /op" [f $t1 100] [f $t2 100] [f $t3 100] [f $t4 100] [f $t5 100]

# insertion au milieu, K fois au même endroit (le nœud est déjà connu)
set c2 [::cl::nth $m]; set c3 [::cv::nth $m]; set c4 [pl_nth $P $m]
set t1 [us {tl_ins L1 $m $K}]
set t2 [us {for {set j 0} {$j < $K} {incr j} { ::cl::insertAfter $c2 [list k -1] }}]
set t3 [us {for {set j 0} {$j < $K} {incr j} { ::cv::insertAfter $c3 [list k -1] }}]
set t4 [us {for {set j 0} {$j < $K} {incr j} { plist insertAfter $P $c4 [list k -1] }}]
set t5 [us {for {set j 0} {$j < 100} {incr j} { linklist insert H $m [list k -1] }}]
ligne "insertion au milieu /op" [f $t1 $K] [f $t2 $K] [f $t3 $K] [f $t4 $K] [f $t5 100]

# retrait au milieu, K fois
set t1 [us {tl_rem L1 $m $K}]
set t2 [us {for {set j 0} {$j < $K} {incr j} { ::cl::removeAfter $c2 }}]
set t3 [us {for {set j 0} {$j < $K} {incr j} { ::cv::removeAfter $c3 }}]
set t4 [us {for {set j 0} {$j < $K} {incr j} { plist removeAfter $P $c4 }}]
ligne "retrait au milieu /op" [f $t1 $K] [f $t2 $K] [f $t3 $K] [f $t4 $K] "—"
set s1 [tl_walk $L1]; set s2 [::cl::walk]; set s3 [::cv::walk]; set s4 [pl_walk $P]
if {[llength [lsort -unique [list $s1 $s2 $s3 $s4]]] != 1} { puts "SOMMES DIFFÉRENTES après $s1 $s2 $s3 $s4" }
