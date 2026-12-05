# t171 (v18n) : trois écarts anciens corrigés.
# 1. type map rendait un opérande tel quel avec l'écriture d'un résultat
#    (1e3 -> 1000.0, 0x1F -> 31) : l'écriture compte quand le corps peut
#    rendre un opérande ($c ? $x : …, min, max…), et une valeur typée
#    rendue telle quelle garde son type.
# 2. la voie des corps (typemap) laissait à une variable de boucle qui
#    parcourt une collection typée son dernier élément sans type.
# 3. (mesure) les boucles imbriquées mettaient à plat chaque élément une
#    fois par paire : une fois par élément distinct.
type def {-compact}v3 list(3).double
type def v3s list.v3
proc {double}dot {{v3}a; {v3}b} {( (p,q,s) = $a; (t,w,z) = $b; $p*$t + $q*$w + $s*$z )}
proc cmp {nom a b} {puts [format "%-34s %s  %s" $nom [expr {$a eq $b ? "=" : "ÉCART ($b)"}] $a]}
proc ord {script} {set ::env(TCL_TYPE_NOVECLOOP) 1; set r [uplevel 1 $script]; unset ::env(TCL_TYPE_NOVECLOOP); return $r}
# 1 (expr garde l'écriture d'un opérande selon la forme : la référence est
# la boucle ordinaire)
set L [list 1 [string trim " 1e3"] 0x10 4]; set M {0 0 0 1}
foreach e {{!$y ? $x : -3 && 2 || $y} {$y ? $x : 0x1F} {!$y ? $x : 0x1F}} {
    cmp "type map : $e" [type map {x} $L {y} $M "($e)"] [ord [list lmap x $L y $M "expr {$e}"]]
}
set D {}; set Z {}
for {set j 0} {$j < 300} {incr j} {lappend D [string trim " 1e3"]; lappend Z 0}
set e {!$y ? $x : -3 && 2 || $y}
cmp "type map : par blocs" [lrange [type map {x} $D {y} $Z "($e)"] 0 3] [lrange [ord [list lmap x $D y $Z "expr {$e}"]] 0 3]
proc f1 {} {
    set {v3s}UT {1 2 3} {4 5 6} {7 8 9}
    set s [dot {1 0 0} {0.5 0 0}]
    foreach u $UT {( s = min(2, $s) )}
    list $s [type get $s]
}
cmp "min(2, \$s) : s typé gardé" [f1] [ord f1]
# 2
proc f2 {} {
    set U {}; set X {}
    for {set j 0} {$j < 40} {incr j} {lappend U [list 0.5 [expr {$j*0.1}] 1.0]; lappend X [expr {$j * 0.5 + 0.25}]}
    set {v3s}UT {*}$U
    set s 0; foreach u $UT x $X {( s = $s - exp(-abs($x)) )}
    list $s [type get $u] [::tcl::unsupported::veclast]
}
set r [f2]
cmp "foreach (typemap) : u typé" [lrange $r 0 1] [lrange [ord f2] 0 1]
puts "  voie : [lindex $r 2]"
# 3
proc f3 {UT R} {lmap p $UT {lmap row $R {( [dot $row $p] )}}}
set U {}; for {set j 0} {$j < 50} {incr j} {lappend U [list [expr {$j*0.1}] 1.0 -0.5]}
set {v3s}UT {*}$U; set {v3s}R {0.36 0.48 -0.8} {-0.8 0.6 0.0} {0.48 0.64 0.6}
cmp "imbriquée : même résultat" [f3 $UT $R] [ord {f3 $UT $R}]
