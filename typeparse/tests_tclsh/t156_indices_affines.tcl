# v18m, étape 3 du plan des chemins : les indices affines. Dans un corps de
# foreach, [lindex $P IDX ?K?] (dans une expression, set v [...], lassign
# [lindex $P IDX] x y) avec IDX = a·i + b ?% m? (i une variable de boucle ;
# b et m tirés de variables fixes, lues à l'appel) devient une colonne lue
# une fois : les indices calculés en C (un lseq lu par son début et son pas),
# les valeurs rassemblées en nombres bruts (cases, objets typés, listes non
# typées). Un indice hors de la liste, une variable de boucle non entière, un
# indice que lindex n'accepterait pas : la boucle ordinaire.
type def point {{double}x; {double}y}
type def poly list.point {-compact}polyc

puts "== profils"
foreach b {
    {lassign [lindex $p $i] xa ya; set s [expr {$s + $xa*$ya}]}
    {set s [expr {$s + [lindex $L $i]*[lindex $L $i+1]}]}
    {set s [expr {$s + [lindex $L [(2*$i + 1)]]}]}
    {set s [expr {$s + [lindex $L [expr {($i + $k) % $n}] 1]}]}
    {set v [lindex $L $n-1-$i]}
    {set s [expr {$s + [lindex $L [expr {$i*$i}]]}]}
    {set s [expr {$s + [lindex $L [lindex $idx $i]]}]}
    {set s [expr {$s + [lindex $L $i]}]; set L 3}
    {set s [expr {$s + [lindex $L $i]}]; incr k}
} {
    set p [::tcl::unsupported::scriptprofile $b]
    puts "  $b\n      pure [dict get $p pure] [expr {[dict get $p pure] ? "paths {[dict get $p paths]}" : "why {[dict get $p why]}"}]"
}

expr {srand(156)}
set N 40
set pts {}
for {set k 0} {$k < $N} {incr k} {lappend pts [list [expr {round((rand()-0.5)*2000)/10.0}] [expr {round((rand()-0.5)*2000)/10.0}]]}
set nums [lmap k [lseq $N] {expr {int((rand()-0.5)*100)}}]
set dbl [type map {x} [lseq $N] {($x*0.25 - 3.0)}]
set sources [list U $pts P [type cast poly $pts] C [type cast polyc $pts] I $nums D $dbl]

proc compare {init corps args} {
    set code "proc essai {[lmap a $args {lindex $a 0}]} {[join $init {; }]; $corps; set r {}; foreach v \[lsort \[info locals\]\] {if {\$v ni {[lmap a $args {lindex $a 0}]}} {lappend r \$v \[set \$v\]}}; return \$r}"
    eval $code
    set vals [lmap a $args {lindex $a 1}]
    ::tcl::unsupported::mapreport clear; ::tcl::unsupported::mapreport on
    set r1 [catch {essai {*}$vals} m1]
    set st [::tcl::unsupported::mapreport get]; ::tcl::unsupported::mapreport off
    set ::env(TCL_TYPE_NOSCRIPTLOOP) 1
    set r2 [catch {essai {*}$vals} m2]
    unset ::env(TCL_TYPE_NOSCRIPTLOOP)
    list [expr {$r1 == $r2 && $m1 eq $m2}] [string match {*vectorized complex*} $st] $m1 $m2
}
puts "== cas fixes"
foreach {nom corps src} {
    aire {set n [llength $p]; set s 0.0; foreach i [lseq $n] {lassign [lindex $p $i] xa ya; lassign [lindex $p [expr {($i+1) % $n}]] xb yb; set s [expr {$s + $xa*$yb - $xb*$ya}]}} {U P C}
    lisse {set n [llength $p]; set s 0.0; foreach i [lseq 1 [expr {$n-2}]] {set s [expr {$s + ([lindex $p $i-1] + 2*[lindex $p $i] + [lindex $p $i+1]) / 4.0}]}} {I D}
    pairs {set n [llength $p]; set s 0.0; foreach i [lseq [expr {$n/2}]] {set s [expr {$s + [lindex $p [expr {2*$i}]] * [lindex $p [expr {2*$i+1}]]}]}} {I D}
    envers {set n [llength $p]; set s 0.0; foreach i [lseq $n] {set s [expr {$s*0.5 + [lindex $p [expr {$n - 1 - $i}]]}]}} {I D}
    sous {set n [llength $p]; set s 0.0; foreach i [lseq $n] {set s [expr {$s + [lindex $p $i 1] - [lindex $p $i 0]}]}} {U P C}
    hors {set n [llength $p]; set s 0.0; foreach i [lseq $n] {set s [expr {$s + [lindex $p $i+1]}]}} {I D}
    nonentier {set s 0.0; foreach i {0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 1.5} {set s [expr {$s + [lindex $p $i]}]}} {I}
    pas3 {set s 0; foreach i [lseq 2 30 3] {set s [expr {$s + [lindex $p $i]}]}} {I}
    negmod {set n [llength $p]; set s 0.0; foreach i [lseq $n] {set s [expr {$s + [lindex $p [expr {($i - 3) % $n}]]}]}} {I D}
} {
    foreach V $src {
        lassign [compare {} $corps [list p [dict get $sources $V]]] ok vec m1 m2
        puts [format "  %-9s %-2s : %s %s" $nom $V [expr {$ok ? "=" : "≠ $m1 / $m2"}] [expr {$vec ? "vectorisé" : "ordinaire"}]]
    }
}

puts "== indices tirés au hasard"
proc idx {} {
    set a [lindex {1 1 1 2 -1 3} [expr {int(rand()*6)}]]
    set b [expr {int(rand()*7) - 2}]
    switch [expr {int(rand()*5)}] {
        0 {return {$i}}
        1 {return [expr {$b >= 0 ? "\$i+$b" : "\$i$b"}]}
        2 {return "\[expr {$a*\$i + $b}\]"}
        3 {return "\[expr {($a*\$i + $b) % \$n}\]"}
        4 {return "\[(\$n - 1 - \$i)\]"}
    }
}
set bad 0; set nb 0; set nvec 0
for {set q 0} {$q < 200} {incr q} {
    set V [lindex {U P C I D} [expr {int(rand()*5)}]]
    set sub [expr {$V in {U P C} ? " [expr {int(rand()*2)}]" : ""}]
    set deb [expr {int(rand()*3)}]
    set corps "set n \[llength \$p\]; set s 0.0; foreach i \[lseq $deb \[expr {\$n-1}\]\] {set s \[expr {\$s + \[lindex \$p [idx]$sub\] * 0.5 - \[lindex \$p [idx]$sub\]}\]}"
    lassign [compare {} $corps [list p [dict get $sources $V]]] ok vec m1 m2
    incr nb
    incr nvec $vec
    if {!$ok} {incr bad; if {$bad < 6} {puts "  ÉCART $V {$corps} : $m1 / $m2"}}
}
puts "  $nb boucles, $nvec vectorisées, $bad écarts"
