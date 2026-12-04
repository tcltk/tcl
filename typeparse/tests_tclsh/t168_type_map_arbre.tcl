# t168 (v18n) : type map lit son expression par l'analyseur d'expr lui-même
# (l'arbre canonique, comme le graphe de forme de la ligne droite) : mêmes
# priorités, mêmes blancs ; ${x}, [( E )] et Inf entrent dans le
# sous-ensemble vectorisable ; le refus cite la partie fautive sous forme
# canonique.
type def {-compact}vd list.double
proc tcl::mathfunc::double2 {v} {expr {$v * 2}}
proc montre {nom e} {
    set X {1.5 -2 0.25 4 3}; set Y {2 0.5 -1 3 1.25}
    set got [type map -report r {x} $X {y} $Y "($e)"]
    set want [lmap x $X y $Y {expr $e}]
    set ok [expr {$got eq $want ? "=" : "ÉCART lmap: $want"}]
    puts [format "%-22s %-10s %s %s" $nom [dict get $r vectorized] $got $ok]
    if {[dict get $r vectorized] eq "no"} {puts "    [lindex [dict get $r body] 0]"}
}
montre "simple"         {$x * $y + 1}
montre "accolades"      {${x} * ${y} + 1}
montre "raccourci"      {[( $x * 2 )] + $y}
montre "raccourci ×2"   {[( [( $x )] - 1 )] * $y}
montre "blancs"         "\$x\n\t*\n  \$y"
montre "-2**2"          {-$x**2}
montre "2**3**2"        {2**3**($y > 1)}
montre "! et =="        {!$x == 0}
montre "?: imbriqués"   {$x > 0 ? $y > 0 ? 1 : 2 : 3}
montre "min à 3"        {min($x, $y, 0.5)}
montre "Inf"            {$x < Inf ? $x : 0}
montre "refus : eq"     {$x eq $y ? 1 : 2}
montre "refus : f"      {$x + double2($y)}
montre "refus : ::"     {$x + $::tcl_platform(pointerSize)}
montre {refus : [cmd]}  {$x + [string length ab]}
puts "profil : [dict get [::tcl::unsupported::exprprofile {${x} + [( $y )]}] mapexpr]"
