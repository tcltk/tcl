# v18m, étape 2 du plan des chemins : un corps de boucle lit des champs
# $a(x) de sa variable de boucle (et lassign $a x y) ; scriptprofile le
# traduit en variables réservées vecP0… associées à leurs chemins (paths), et
# la boucle complexe lit ces colonnes une fois, en nombres bruts : sur des
# cases, à leur pas ; sur des objets, un champ par rang en un passage. La
# variable de boucle elle-même n'est pas éclatée en objets si le corps ne la
# lit pas : seul son dernier élément est écrit à la fin.
type def point {{double}x; {double}y}
type def poly list.point {-compact}polyc
type def px {{int(u,8)}r; {int(s,32)}k; {double}w}
type def pxs list.px {-compact}pxc

puts "== profils"
foreach b {
    {expr {s = $s + $a(x)*$a(y)}}
    {set s [expr {$s + $a(x)*$a(y)}]}
    {lassign $a xa ya; set s [expr {$s + $xa*$ya}]}
    {set v $a(x)}
    {expr {s = $s + $a($k)}}
    {expr {s = $s + $vecP0}}
    {lassign [f] x y}
} {
    set p [::tcl::unsupported::scriptprofile $b]
    puts "  $b\n      pure [dict get $p pure] [expr {[dict get $p pure] ? "expr {[dict get $p expr]} paths {[dict get $p paths]}" : "why {[dict get $p why]}"}]"
}

set N 64
set pts {}; set pxl {}
expr {srand(155)}
for {set k 0} {$k < $N} {incr k} {
    lappend pts [list [expr {round((rand()-0.5)*2000)/10.0}] [expr {round((rand()-0.5)*2000)/10.0}]]
    lappend pxl [list [expr {int(rand()*256)}] [expr {int((rand()-0.5)*1000)}] [expr {round(rand()*1000)/8.0}]]
}
set P [type cast poly $pts];  set C [type cast polyc $pts]
set X [type cast pxs $pxl];   set XC [type cast pxc $pxl]

# une boucle, vectorisée puis ordinaire : mêmes variables à la fin
proc compare {nom init corps L} {
    set code "proc essai {L} {[join $init {; }]; foreach a \$L {$corps}; set r {}; foreach v \[lsort \[info locals\]\] {if {\$v ne {L}} {lappend r \$v \[set \$v\]}}; return \$r}"
    eval $code
    ::tcl::unsupported::mapreport clear; ::tcl::unsupported::mapreport on
    set r1 [catch {essai $L} m1]
    set st [::tcl::unsupported::mapreport get]; ::tcl::unsupported::mapreport off
    set ::env(TCL_TYPE_NOSCRIPTLOOP) 1
    set r2 [catch {essai $L} m2]
    unset ::env(TCL_TYPE_NOSCRIPTLOOP)
    set vec [string match {*vectorized complex*} $st]
    return [list [expr {$r1 == $r2 && $m1 eq $m2}] $vec $m1 $m2]
}
puts "== cas fixes"
foreach {nom init corps champs} {
    produit   {{set s 0.0}} {expr {s = $s + $a(x)*$a(y)}} xy
    set       {{set s 0.0}} {set s [expr {$s + $a(x) - $a(y)}]} xy
    lassign   {{set s 0.0}} {lassign $a xa ya; set s [expr {$s + $xa*$ya}]} xy
    boite     {{set x0 Inf} {set x1 -Inf}} {expr {x0 = min($x0, $a(x)); x1 = max($x1, $a(x))}} xy
    compte    {{set c 0}} {if {$a(x) > 0 && $a(y) > 0} {incr c}} xy
    entiers   {{set s 0}} {incr s $a(k)} rk
    entiers2  {{set s 0} {set t 0.0}} {set s [expr {$s + $a(r)*$a(k)}]; set t [expr {$t + $a(w)}]} rk
    rang      {{set s 0.0}} {expr {s = $s + $a(0) + $a(1)}} xy
} {
    foreach V [expr {$champs eq "xy" ? {P C} : {X XC}}] {
        lassign [compare $nom $init $corps [set $V]] ok vec m1 m2
        puts [format "  %-9s %-3s : %s %s" $nom $V [expr {$ok ? "=" : "≠ $m1 / $m2"}] [expr {$vec ? "vectorisé" : "ordinaire"}]]
    }
}

puts "== corps tirés au hasard"
set feuilles {{$a(x)} {$a(y)} {$a(0)} {$a(1)} {$xa} {$ya} 1.5 2 {$s}}
proc terme {} {
    global feuilles
    set f [lindex $feuilles [expr {int(rand()*[llength $feuilles])}]]
    set op [lindex {+ - *} [expr {int(rand()*3)}]]
    set g [lindex $feuilles [expr {int(rand()*[llength $feuilles])}]]
    return "$f $op $g"
}
set bad 0; set nb 0; set nvec 0
for {set q 0} {$q < 150} {incr q} {
    set corps {}
    if {rand() < 0.5} {append corps "lassign \$a xa ya; "} else {append corps "set xa \$a(x); set ya \$a(y); "}
    switch [expr {int(rand()*4)}] {
        0 {append corps "set s \[expr {[terme]}\]"}
        1 {append corps "expr {s = \$s + [terme]}"}
        2 {append corps "if {[terme] > 0} {set s \[expr {\$s + [terme]}\]}"}
        3 {append corps "expr {s = max(\$s, [terme])}"}
    }
    foreach V {P C} {
        lassign [compare r {{set s 0.0}} $corps [set $V]] ok vec m1 m2
        incr nb
        incr nvec $vec
        if {!$ok} {incr bad; if {$bad < 6} {puts "  ÉCART $V {$corps} : $m1 / $m2"}}
    }
}
puts "  $nb boucles, [expr {$nvec > $nb/2 ? "la plupart" : $nvec}] vectorisées, $bad écarts"
