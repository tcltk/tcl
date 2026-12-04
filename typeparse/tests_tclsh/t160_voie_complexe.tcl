# v18m : la voie complexe (le corps pur d'un foreach, pli par pli) ne
# parcourt plus l'arbre de l'expression à chaque élément. Le corps est
# traduit une fois en programme linéaire (pile, sauts pour ?: && ||) ; s'il
# ne calcule qu'en flottants sur des entrées toutes doubles, en programme
# flottant ; et alors ses sous-calculs qui ne lisent aucune variable écrite
# par le corps se font par blocs (comme type map), le reste (s = s + T...)
# élément par élément ou d'un trait. Une liste de boucle en cases, ou un
# lseq d'entiers, se lit comme une colonne. Chaque boucle est comparée dans
# quatre réglages : par défaut, TCL_TYPE_NOBLOCK, TCL_TYPE_NOLINEAR (l'arbre)
# et TCL_TYPE_NOVECLOOP (la boucle ordinaire) : mêmes variables à la fin.
type def point {{double}x; {double}y}
type def {-compact}polyc list.point

proc essai {nom init corps args} {
    set code "proc p {L} {[join $init {; }]; foreach a \$L {$corps}; set r {}; foreach v \[lsort \[info locals\]\] {if {\$v ne {L}} {lappend r \$v \[set \$v\]}}; return \$r}"
    eval $code
    set res {}
    foreach reglage {{} TCL_TYPE_NOBLOCK TCL_TYPE_NOLINEAR TCL_TYPE_NOVECLOOP} {
	if {$reglage ne {}} {set ::env($reglage) 1}
	::tcl::unsupported::mapreport clear
	::tcl::unsupported::mapreport on
	set r [list [catch {p {*}$args} m] $m]
	::tcl::unsupported::mapreport off
	set prog ordinaire
	dict for {lieu st} [::tcl::unsupported::mapreport get] {
	    foreach pg {blocks float linear tree} {
		if {[dict exists $st "program $pg"]} {set prog $pg}
	    }
	    if {[dict exists $st {vectorized simple}]} {set prog simple}
	    if {$prog eq "ordinaire"} {
		foreach k [dict keys $st declined*] {set prog [string range $k 10 end]}
	    }
	}
	if {$reglage ne {}} {unset ::env($reglage)}
	lappend res $r $prog
    }
    lassign $res r0 p0 r1 p1 r2 p2 r3 p3
    set ok [expr {$r0 eq $r1 && $r0 eq $r2 && $r0 eq $r3}]
    puts [format "  %-34s %s  %s / %s / %s" $nom [expr {$ok ? "=" : "ÉCART"}] $p0 $p1 $p2]
    if {!$ok} {puts "    $r0\n    $r1\n    $r2\n    $r3"}
}

expr {srand(160)}
set pts [lmap i [lseq 600] {list [expr {round((rand()-0.5)*2000)/8.0}] [expr {round(rand()*1000)/8.0}]}]
set P [type cast polyc $pts]
set D [lmap i [lseq 600] {expr {(rand()-0.5)*100}}]
set I [lseq 600]
set Z [lreplace $D 300 300 0.0]

puts "== programmes"
essai "somme de produits (champs)" {{set s 0.0}} {set s [expr {$s + $a(x)*$a(y)}]} $P
essai "deux cumuls, sqrt" {{set s 0.0} {set t 0.0}} {set s [expr {$s + $a(x)*$a(y)}]; set t [expr {$t + sqrt($a(x)*$a(x) + $a(y)*$a(y))}]} $P
essai "cumul multiplicatif (simple)" {{set s 1.0}} {set s [expr {$s * (1.0 + $a/1000.0)}]} $D
essai "cumul multiplicatif et somme" {{set s 1.0} {set t 0.0}} {set s [expr {$s * (1.0 + $a/1000.0)}]; set t [expr {$t + $a}]} $D
essai "différence et somme" {{set s 0.0} {set t 0.0}} {set s [expr {$s - 2.0*$a}]; set t [expr {$t + $a}]} $D
essai "temporaire puis cumul" {{set s 0.0}} {set u [expr {$a*$a}]; set s [expr {$s + $u/2.0}]} $D
essai "départ entier (set s 0)" {{set s 0} {set t 0.0}} {set s [expr {$s + $a*0.5}]; set t [expr {$t + 1.0}]} $D
essai "if et incr" {{set c 0}} {if {$a > 0} {incr c}} $D
essai "maximum et somme" {{set mx -1.0} {set s 0.0}} {set s [expr {$s + $a}]; if {$a > $mx} {set mx $a}} $D
essai "lseq d'entiers" {{set s 0} {set t 0}} {set s [expr {$s + $a*$a}]; set t [expr {$t + $a}]} $I
essai "lseq, flottants" {{set s 0.0} {set t 0.0}} {set s [expr {$s + sqrt($a)}]; set t [expr {$t + 1.0}]} $I

puts "== refus et repli"
essai "division par zéro dans un bloc" {{set s 0.0} {set t 0.0}} {set s [expr {$s + 1.0/$a}]; set t [expr {$t + $a}]} $Z
essai "dépassement du cumul" {{set s 1.0} {set t 0.0}} {set s [expr {$s * 1e10}]; set t [expr {$t + 1.0}]} $D
essai "départ non canonique" {{set mx -1e300}} {if {$a > $mx} {set mx $a}} $D
essai "liste courte (99)" {{set s 0.0} {set t 0.0}} {set s [expr {$s + $a}]; set t [expr {$t - $a}]} [lrange $D 0 98]
