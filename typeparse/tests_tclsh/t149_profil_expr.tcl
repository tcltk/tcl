# v18l : expr diagnostique sa vectorisabilité (::tcl::unsupported::exprprofile)
# Le profil est tiré de l'arbre que ParseExpr construit pour compiler : pur
# (le sous-ensemble que l'évaluateur de type map compile en nombres bruts)
# ou la raison du refus ; variables lues, écrites ; parmi les écrites, les
# portées d'une évaluation à la suivante (lues avant d'être écrites : les
# accumulateurs), les temporaires, les cumuls additifs (s = $s + E, s lu
# nulle part ailleurs), les écritures conditionnelles (sous ?:, &&, ||).
proc P {e} {
    if {[catch {::tcl::unsupported::exprprofile $e} d]} {return "ERREUR $d"}
    dict remove $d mapexpr
}
puts "== formes"
foreach e {
    {$s + $x*$x}
    {s = $s + $x*$x}
    {s = $s + $x*$x; m = max($m, $x)}
    {d = $x - 1; s = $s + $d*$d}
    {s = ($s + $x)}
    {s = $x + $s}
    {s = $s - $x}
    {s = $s + $s*$x}
    {s = $s + $x; s = $s + $y}
    {s = $s + $x; t = $t + $s}
    {a = (b = $x + 1) * 2}
    {c = $x > 0 ? $c + 1 : $c}
    {$x > 0 ? (p = $p + $x) : (n = $n + $x)}
    {$x > 0 && (c = $c + 1)}
    {m = $x; m = max($m, $y)}
    {s = $s + sqrt($x) + hypot($x, $y)}
} {
    puts [format "%-40s %s" $e [P $e]]
}
puts "== refus et leur raison"
foreach e {
    {s = $s + [llength $L]}
    {$a eq "x"}
    {s = $s + $a(1)}
    {s = $s + $ns::v}
    {(a, b) = [list 1 2]}
    {x is int}
    {s = $s + "abc"}
    {s = $s + rand()}
    {s = $s + $x << 2}
    {$x in {1 2}}
    {s = $s +}
} {
    set d [P $e]
    puts [format "%-40s %s" $e [expr {[string match ERREUR* $d] ? $d : [list [dict get $d pure] [dict get $d why]]}]]
}
puts "== accord avec l'analyseur de type map, au hasard"
expr {srand(759)}
proc r n {expr {int(rand()*$n)}}
proc leaf {} { lindex {$x $y 1 2.5 0 -3 1e3 $z {"a"} {{b}} true 0x1F .5 ${x} {$a(1)} {[f]} 1_000 Inf 0b101 +4} [r 20] }
proc gen {d} {
    if {$d <= 0} {return [leaf]}
    switch [r 9] {
	0 {return "([gen [expr {$d-1}]])"}
	1 {return "-[gen [expr {$d-1}]]"}
	2 {return "![gen [expr {$d-1}]]"}
	3 {return "[gen [expr {$d-1}]] [lindex {+ - * / % ** < <= > >= == != && ||} [r 14]] [gen [expr {$d-1}]]"}
	4 {return "[gen [expr {$d-1}]] ? [gen [expr {$d-1}]] : [gen [expr {$d-1}]]"}
	5 {return "[lindex {sqrt abs sin floor round int double exp} [r 8]]([gen [expr {$d-1}]])"}
	6 {return "[lindex {min max hypot pow atan2 fmod} [r 6]]([gen [expr {$d-1}]], [gen [expr {$d-1}]])"}
	7 {return "[lindex {rand srand entier wide bool isqrt} [r 6]]([gen [expr {$d-1}]])"}
	8 {return "[gen [expr {$d-1}]] [lindex {& | ^ << >> eq ne in ni} [r 9]] [gen [expr {$d-1}]]"}
    }
}
set n 0; set bad 0; set known 0; set pure 0
for {set i 0} {$i < 1500} {incr i} {
    set e [gen [expr {1 + [r 4]}]]
    if {[catch {::tcl::unsupported::exprprofile $e} d]} continue
    incr n
    incr pure [dict get $d pure]
    if {[dict get $d pure] != [dict get $d mapexpr]} {
	# connus jusqu'à v18n : ${x} et Inf, qu'expr lit et que l'ancien
	# lexique de type map ne connaissait pas ; depuis, type map lit
	# l'arbre d'expr même : il n'en reste aucun
	if {[string match {*$\{*} $e] || [string match *Inf* $e]} {incr known; continue}
	incr bad
	if {$bad <= 5} {puts "ÉCART $e : profil [dict get $d pure], type map [dict get $d mapexpr]"}
    }
}
puts "$n expressions, $pure pures, $bad écarts ($known connus : \${x}, Inf)"
