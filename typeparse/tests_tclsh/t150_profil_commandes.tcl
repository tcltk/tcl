# v18l, étape 2 : chaque commande rend le diagnostic de sa vectorisabilité
# (::tcl::unsupported::scriptprofile). Un corps de boucle est traduit,
# commande par commande, en une expression de la TIP 759 équivalente, que le
# profil d'expr analyse. set, incr, expr, (E), if, lappend ont un profil ;
# toute autre commande rend le corps impur, avec sa raison.
proc S {b} {
    set d [::tcl::unsupported::scriptprofile $b]
    if {[dict get $d pure]} {
	return [list pure [dict get $d expr] carried [dict get $d carried] \
		temps [dict get $d temps] folds [dict get $d folds] \
		conditional [dict get $d conditional] collects \
		[dict get $d collects] integers [dict get $d integers]]
    }
    list impure [dict get $d why] [dict get $d command]
}
puts "== corps purs"
foreach b {
    {set s [expr {$s + $x*$x}]}
    {(s = $s + $x*$x)}
    {expr {s = $s + $x*$x; m = max($m, $x)}}
    {set d [expr {$x - 1}]; set s [expr {$s + $d*$d}]}
    {incr n; incr t $x}
    {if {$x > 0} {incr p} elseif {$x < 0} {incr n} else {incr z}}
    {if {$x > 0} then {set s [expr {$s + $x}]}}
    {lappend L [expr {$x * 2}]}
    {set y $x; set s [expr {$s + $y}]}
    {set c 0}
} {
    puts "[string trim $b]\n    [S $b]"
}
puts "== corps impurs"
foreach b {
    {puts $x}
    {set s [expr $s + $x]}
    {set s [string length $x]}
    {set s [expr {$s + $x}]; continue}
    {set a(1) $x}
    {lappend L $x; set s [expr {$s + [llength $L]}]}
    {lappend L $x; set L 0}
    {$cmd $x}
    {if {$x} {puts a}}
    {set s [expr {$s + $x}] ; foreach y $Y {incr s}}
} {
    puts [format "%-50s %s" [string trim $b] [S $b]]
}
puts "== une commande redéfinie n'a plus de profil"
namespace eval ::p150 {
    proc incr {args} {}
    set d [::tcl::unsupported::scriptprofile {incr n}]
    puts "incr redéfinie : [dict get $d pure] [dict get $d why] [dict get $d command]"
}
puts "incr d'origine : [S {incr n}]"
puts "== tout corps que la boucle compile aujourd'hui est pur"
set ok 0; set bad {}
foreach b {
    {set s [expr {$s + $x}]} {set s [expr {$s + $x*$y - 1}]} {(s = $s + $x)}
    {incr s $x} {incr s} {expr {$x * 2}} {($x + $y)}
} {
    if {[dict get [::tcl::unsupported::scriptprofile $b] pure]} {incr ok} else {lappend bad $b}
}
puts "$ok purs, écarts : $bad"
