# t165 : le graphe de forme fait par l'analyseur d'expr à la compilation du
# corps (AuxData du bytecode), lié aux types ; straight -graph
type def {-compact}m2 list(2).list(2).double
type def {-compact}vec3 list(3).double
proc {m2}inv2 {{m2}m} {( ((a,b),(c,d)) = $m; det = $a*$d - $b*$c;
    (($d/$det, -$b/$det), (-$c/$det, $a/$det)) )}
proc {vec3}cross {{vec3}u; {vec3}v} {( (a,b,c) = $u; (d,e,f) = $v;
    ($b*$f - $c*$e, $c*$d - $a*$f, $a*$e - $b*$d) )}
proc {double}dot {{vec3}u; {vec3}v} {( (a,b,c) = $u; (d,e,f) = $v; $a*$d + $b*$e + $c*$f )}
proc {double}triple {{vec3}u; {vec3}v; {vec3}w} {( [dot $u [cross $v $w]] )}
set {m2}M {2.0 1.0} {7.0 4.0}
set {vec3}U 1.0 2.0 3.0; set {vec3}V 0.5 -1.0 2.0; set {vec3}W 0.0 1.0 1.0
puts "== graphes"
foreach p {inv2 cross triple} {puts "  $p : [::tcl::unsupported::straight -graph $p]"}
puts "  [inv2 $M] [triple $U $V $W]"
puts "== corps entouré de blancs (comme le corps : une expression ou pas)"
proc {m2}avant {{m2}m} {
    ( ((a,b),(c,d)) = $m; (($d, $b), ($c, $a)) )}
puts "  avant : [::tcl::unsupported::straight avant] [catch {avant $M} e] $e"
proc {m2}apres {{m2}m} {( ((a,b),(c,d)) = $m; (($d, $b), ($c, $a)) )
}
puts "  après une fin de ligne : [::tcl::unsupported::straight apres] [catch {apres $M} e] $e"
proc {m2}blancs {{m2}m} {
    ( ((a,b),(c,d)) = $m; (($d, $b), ($c, $a)) )
}
puts "  blancs : [::tcl::unsupported::straight blancs] [catch {blancs $M} e] $e"
puts "== diagnostics de l'analyseur (le morceau en cause)"
proc {m2}chaine {{m2}m} {( ((a,b),(c,d)) = $m; (($a, "x"), ($c, $d)) )}
proc {m2}compare {{m2}m} {( ((a,b),(c,d)) = $m; (($a < $b, $b), ($c, $d)) )}
proc {m2}cond {{m2}m} {( ((a,b),(c,d)) = $m; (($a > 0 ? $a : $b, $b), ($c, $d)) )}
proc {m2}fonction {{m2}m} {( ((a,b),(c,d)) = $m; ((round($a), $b), ($c, $d)) )}
proc {m2}cmd {{m2}m} {( ((a,b),(c,d)) = $m; (([llength $m], $b), ($c, $d)) )}
proc {m2}instr {{m2}m} {( ((a,b),(c,d)) = $m; set x 1; (($a, $b), ($c, $d)) )}
foreach p {chaine compare cond fonction cmd} {
    puts "  $p : [::tcl::unsupported::straight $p]"
}
puts "  instr : [::tcl::unsupported::straight instr]"
puts "== -graph sur une procédure refusée : le rapport"
puts "  [::tcl::unsupported::straight -graph chaine]"
puts "  [catch {::tcl::unsupported::straight -graphe inv2} e] $e"
puts "== le raccourci imbriqué \[( E )\] (TIP 759)"
proc {double}dbl {{double}x} {( 2.0*$x )}
proc {m2}r1 {{m2}m} {( ((a,b),(c,d)) = $m; (([( $a + 1.0 )] * 2.0, $b), ($c, $d)) )}
proc {m2}r2 {{m2}m} {( ((a,b),(c,d)) = $m; (([dbl [( $a + 1.0 )]], $b), ($c, $d)) )}
proc {m2}r3 {{m2}m} {( ((a,b),(c,d)) = $m; e = [( $a*$d )]; (($e, $b), ($c, $d)) )}
proc {m2}r4 {{m2}m} {( ((a,b),(c,d)) = $m; ([( $a, $b )], ($c, $d)) )}
proc {m2}r5 {{m2}m} {( ((a,b),(c,d)) = $m; (([( $a > 0.0 )], $b), ($c, $d)) )}
proc {m2}r6 {{m2}m} {( ((a,b),(c,d)) = $m; (([dbl [( 1 + 2 )]], $b), ($c, $d)) )}
proc {m2}r7 {{m2}m} {( ((a,b),(c,d)) = $m; (([ ( $a + 1.0 ) ], $b), ($c, $d)) )}
foreach p {r1 r2 r3 r4 r5 r6 r7} {
    set s [::tcl::unsupported::straight $p]
    set v1 [list [catch {$p $M} e] $e]
    set ::env(TCL_TYPE_NOSTRAIGHT) 1
    set v2 [list [catch {$p $M} e] $e]
    unset ::env(TCL_TYPE_NOSTRAIGHT)
    puts "  $p : [expr {$v1 eq $v2 ? "=" : "≠"}] $v1 : $s"
}
