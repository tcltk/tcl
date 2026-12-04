# t163 : la ligne droite avant la liaison (arguments déjà typés), le retour direct d'un produit
# (mêmes résultats que TCL_TYPE_NOSTRAIGHT=1)
type def cplx {{double}re; {double}im}
type def autre {{double}re; {double}im}
type def {-compact}v2 list(2).double
proc {cplx}cm {{cplx}z; {cplx}w} {( (a,b) = $z; (c,d) = $w; ($a*$c - $b*$d, $a*$d + $b*$c) )}
proc {cplx}sc {{cplx}z; {double}k} {( (a,b) = $z; ($a*$k, $b*$k) )}
proc {cplx}dv {{cplx}z; {cplx}w} {( (a,b) = $z; (c,d) = $w; ($a/$c, $b/$d) )}
proc {cplx}df {{cplx}z; {double}k = 2.0} {( (a,b) = $z; ($a*$k, $b*$k) )}
set {cplx}Z 0.3 0.4; set {cplx}W 0.5 -0.2; set {autre}A 1.0 2.0; set {v2}V 1.0 2.0
puts "typés      [cm $Z $W] [type get [cm $Z $W]]"
puts "nus        [cm {0.3 0.4} {0.5 -0.2}]"
puts "autre type [catch {cm $A $W} e] $e"
puts "v2         [catch {cm $V $W} e] $e"
puts "k double   [sc $Z 2.0]  k int [sc $Z 2]  k chaîne [catch {sc $Z x} e] $e"
puts "division 0 [dv $Z {0.0 1.0}] / [catch {dv $Z [cm $W {0.0 0.0}]} e] $e"
puts "défaut     [df $Z] [df $Z 3.0]"
puts "nombre     [catch {cm $Z} e] $e"
puts "trop       [catch {cm $Z $W $W} e] $e"
set {cplx}R [cm $Z $W]; puts "chaîne     [cm $R $R]"
trace add execution cm enter {apply {args {puts "  trace: [lindex $args 0]"}}}
puts "trace      [cm $Z $W]"
trace remove execution cm enter {apply {args {puts "  trace: [lindex $args 0]"}}}
type forget cplx; type def cplx {{double}re; {double}im}; set {cplx}Z 0.3 0.4; set {cplx}W 0.5 -0.2
puts "redéfini   [cm $Z $W] [cm {1.0 0.0} {0.0 1.0}]"
interp create s; s eval {type def cplx {{double}re; {double}im}
proc {cplx}cm {{cplx}z; {cplx}w} {( (a,b) = $z; (c,d) = $w; ($a*$c - $b*$d, $a*$d + $b*$c) )}
set {cplx}Z 0.3 0.4}
s limit commands -value [expr {[s eval info cmdcount]+1000}]
puts "limite     [catch {s eval {for {set i 0} {1} {incr i} {cm $Z $Z}}} e] $e"
interp delete s
for {set i 0} {$i < 300} {incr i} {cm $Z $W; sc $Z 1.5; cm {1 2} {3 4}}
proc {double}compte {} {return 0.0}
puts "sans argument : [compte]"

puts "== sous-expressions partagées entre les feuilles"
type def {-compact}m2 list(2).list(2).double
# le déterminant écrit dans chaque feuille, des produits commutés
proc {m2}inv2d {{m2}m} {( ((a,b),(c,d)) = $m;
    (($d/($a*$d - $b*$c), -$b/($d*$a - $c*$b)),
     (-$c/($a*$d - $b*$c), $a/($a*$d - $c*$b))) )}
puts "  [::tcl::unsupported::straight inv2d]"
set {m2}M2 {2.0 1.0} {7.0 4.0}
puts "  [inv2d $M2]"
puts "  singulière : [catch {inv2d {{1.0 2.0} {2.0 4.0}}} e] $e"

puts "== renommages (affectations de confort)"
proc {m2}inv2n {{m2}m} {( ((a,b),(c,d)) = $m; det = $a*$d - $b*$c;
    (($d/$det, -$b/$det), (-$c/$det, $a/$det)) )}
proc {m2}echange {{m2}m} {( ((a,b),(c,d)) = $m; (p,q) = ($a+$b, $c+$d); (p,q) = ($q, $p);
    s = $p*2.0; s = $s + $q; (($p, $q), ($s, $a)) )}
proc {m2}entier {{m2}m} {( ((a,b),(c,d)) = $m; n = 2; (($a*$n, $b), ($c, $d)) )}
proc {m2}param {{m2}m; {double}k} {( ((a,b),(c,d)) = $m; k = $k*2.0; (($a*$k, $b), ($c, $d)) )}
foreach p {inv2n echange entier param} {puts "  $p : [lrange [::tcl::unsupported::straight $p] 0 0]"}
puts "  [inv2n $M2] [echange $M2] [entier $M2] [param $M2 1.5]"
