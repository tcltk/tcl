# t164 : procédures typées développées dans la ligne droite ([cross $u $v]),
# noms de sous-structures ((r0,r1,r2) = $m), retour d'un double ; chaque
# résultat comparé au corps ordinaire (TCL_TYPE_NOSTRAIGHT=1)
type def {-compact}vec3 list(3).double
type def {-compact}lst3 list(3).double
type def {-compact}mat3 list(3).list(3).double
type def {-compact}mat3v list(3).vec3
type def cplx {{double}re; {double}im}
type def {-compact}v2 list(2).double
type def {-compact}m22 list(2).v2
type def {-compact}v3f list(3).double(32)
type def two {{double}x; {double}y}
proc {vec3}cross {{vec3}u; {vec3}v} {( (a,b,c) = $u; (d,e,f) = $v;
    ($b*$f - $c*$e, $c*$d - $a*$f, $a*$e - $b*$d) )}
proc {double}dot {{vec3}u; {vec3}v} {( (a,b,c) = $u; (d,e,f) = $v; $a*$d + $b*$e + $c*$f )}
proc {lst3}l3 {{vec3}u} {( (a,b,c) = $u; ($a, $b, $c) )}
proc {cplx}cx {{vec3}u} {( (a,b,c) = $u; ($a, $b) )}
proc {v2}vv {{vec3}u} {( (a,b,c) = $u; ($a, $b) )}
proc {v3f}cf {{v3f}u} {( (a,b,c) = $u; ($a, $b, $c) )}
proc {double}pp {{two}p} {( $p(x) )}
proc {double}inv {{double}x} {( 1.0/$x )}
proc {double}moitie {{double}x} {( $x/2 )}

# l'inverse 3×3 par les produits vectoriels des lignes
proc {mat3}inv3 {{mat3v}m} {( (r0, r1, r2) = $m;
    ((A,B,C), (D,E,F), (G,H,I)) = ([cross $r1 $r2], [cross $r2 $r0], [cross $r0 $r1]);
    det = [dot $r0 [cross $r1 $r2]];
    (($A/$det, $D/$det, $G/$det), ($B/$det, $E/$det, $H/$det), ($C/$det, $F/$det, $I/$det)) )}
proc {mat3v}B1 {{mat3v}m} {( ([l3 $m(0)], $m(1), $m(2)) )}
proc {m22}C1 {{mat3v}m} {( ([cx $m(0)], [vv $m(1)]) )}
proc {mat3}C2 {{mat3v}m} {( ($m(0), $m(1), $m(2)) )}
proc {v2}D2 {{mat3v}m} {( r = [cross $m(0) $m(1)]; s = $r; ($s(0), $r(2)) )}
proc {v2}D3 {{mat3v}m} {( (A,B,C) = [l3 $m(0)]; ($A, $C) )}
proc {vec3}F4 {{mat3v}m} {( (r0,r1,r2) = $m; [cross $r1 $r2] )}
proc {v2}F7 {{mat3v}m} {( (A,B,C) = $m(1); ($A, $C) )}
proc {double}F8 {{mat3v}m} {( $m(1.2) )}
proc {vec3}G1 {{mat3}m} {( (r0,r1,r2) = $m; [cross $r1 $r2] )}
proc {cplx}G2 {{mat3}m} {( (r0,r1,r2) = $m; [cx $r1] )}
proc {double}G5 {{mat3}m} {( (r0,r1,r2) = $m; (a,b,c) = $r1; $a )}
proc {double}G6 {{mat3v}m} {( (A,B,C) = [cross $m(0) $m(1)]; [inv $A] + [moitie 3.0] )}
proc {vec3}seul {{vec3}u; {vec3}v} {( [cross $u $v] )}
proc {v2}di {{v2}p} {( (x,y) = $p; ([inv $x], [inv $y]) )}
# refusés (le corps échoue, ou change la valeur)
proc {v2}D1 {{mat3v}m} {( (A,B) = [cross $m(0) $m(1)]; ($A, $B) )}
proc {v2}E1 {{mat3v}m} {( (2.0*[cross $m(0) $m(1)], 1.0) )}
proc {mat3v}E3 {{mat3v}m} {( ([cross [l3 $m(0)] $m(1)], $m(1), $m(2)) )}
proc {double}F9 {{mat3v}m} {( (r0,r1,r2) = $m; 2.0*$r1(2) )}
proc {v3f}G4 {{mat3}m} {( (r0,r1,r2) = $m; [cf $r1] )}
proc {double}G7 {{mat3}m} {( (r0,r1,r2) = $m; [pp $r1] )}
proc {vec3}rec {{vec3}u} {( [rec $u] )}

set {mat3v}N {2.0 0.0 1.0} {1.0 3.0 0.0} {0.0 1.0 4.0}
set {mat3}M {2.0 0.0 1.0} {1.0 3.0 0.0} {0.0 1.0 4.0}
set {mat3}M2 {0.1 0.2 0.3} {0.1 0.2 0.3} {0.1 0.2 0.3}
set {vec3}U 1.0 2.0 3.0; set {vec3}V 0.5 -1.0 2.0
set {v2}Z 0.0 2.0
proc both {cmd} {
    set r1 [list [catch {uplevel #0 $cmd} m] $m]
    set ::env(TCL_TYPE_NOSTRAIGHT) 1
    set r2 [list [catch {uplevel #0 $cmd} m] $m]
    unset ::env(TCL_TYPE_NOSTRAIGHT)
    expr {$r1 eq $r2 ? "= $r1" : "≠ $r1 / $r2"}
}
puts "== en ligne droite"
foreach {p a} {inv3 {$N} B1 {$N} C1 {$N} C2 {$N} D2 {$N} D3 {$N} F4 {$N} F7 {$N} F8 {$N}
	G1 {$M} G2 {$M} G5 {$M} G6 {$N} seul {$U $V} di {$Z} dot {$U $V}} {
    puts "  $p : [::tcl::unsupported::straight $p]"
    puts "    [both "$p $a"]"
}
puts "== refusés"
foreach {p a} {D1 {$N} E1 {$N} E3 {$N} F9 {$N} G4 {$M2} G7 {$M} rec {$U}} {
    puts "  $p : [lrange [::tcl::unsupported::straight $p] 0 0]"
    if {$p ne "rec"} {puts "    [both "$p $a"]"}
}
puts "== la procédure développée change"
proc {vec3}cross {{vec3}u; {vec3}v} {( (a,b,c) = $u; (d,e,f) = $v; ($a, $b, $c) )}
puts "  redéfinie : [both {F4 $N}]"
trace add execution cross enter {apply {args {puts "  (trace cross)"}}}
puts "  tracée : [both {F4 $N}]"
trace remove execution cross enter {apply {args {puts "  (trace cross)"}}}
rename cross cross2
puts "  renommée : [both {F4 $N}] [lrange [::tcl::unsupported::straight F4] 0 0]"
rename cross2 cross
puts "  rendue : [both {F4 $N}] [lrange [::tcl::unsupported::straight F4] 0 0]"
namespace eval ns {
    proc {vec3}cross {{vec3}u; {vec3}v} {( (a,b,c) = $u; (d,e,f) = $v; (1.0, 2.0, 3.0) )}
    proc {vec3}F4 {{mat3v}m} {( (r0,r1,r2) = $m; [cross $r1 $r2] )}
    proc {vec3}F5 {{mat3v}m} {( (r0,r1,r2) = $m; [::cross $r1 $r2] )}
}
puts "  espace de noms : [both {ns::F4 $N}] [both {ns::F5 $N}]"
namespace eval ns {rename cross {}}
puts "  masquage retiré : [both {ns::F4 $N}]"

puts "== arguments non lus vérifiés avant la ligne droite"
proc {v2}ignore {{v2}p; {cplx}w; {double}k} {( (x,y) = $p; ($x, $y) )}
set {cplx}W 1.0 2.0
puts "  [both {ignore $Z $W 1.5}]"
puts "  [both {ignore $Z $U 1.5}]"
puts "  [both {ignore $Z $W x}]"
puts "  [both {ignore $Z $W 2}]"
