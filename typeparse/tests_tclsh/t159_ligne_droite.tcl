# v18m : une procédure typée dont le corps est une seule expression, un
# tuple de la forme du type de retour (une liste en cases de longueur fixe,
# de flottants), dont les feuilles calculent en flottants sur $P(i.chemin)
# (paramètres typés en cases) et sur des paramètres {double}, s'exécute en
# programme en ligne droite : entrées lues dans les cases, résultat écrit
# dans des cases neuves. Chaque cas est comparé à l'exécution ordinaire
# (TCL_TYPE_NOSTRAIGHT) : même texte, même type, même rangement, même
# erreur.
type def {-compact}matrix list(3).list(3).double
type def pt {{double}x; {double}y}
type def {-compact}seg list(2).pt
type def {-compact}v2f list(2).double(32)
type def {-compact}v3 list(3).double

proc {matrix}matmul@ari {{matrix}M; {matrix}N} {(
    (($M(0.0) * $N(0.0) + $M(0.1) * $N(1.0) + $M(0.2) * $N(2.0)),
     ($M(0.0) * $N(0.1) + $M(0.1) * $N(1.1) + $M(0.2) * $N(2.1)),
     ($M(0.0) * $N(0.2) + $M(0.1) * $N(1.2) + $M(0.2) * $N(2.2))),
    (($M(1.0) * $N(0.0) + $M(1.1) * $N(1.0) + $M(1.2) * $N(2.0)),
     ($M(1.0) * $N(0.1) + $M(1.1) * $N(1.1) + $M(1.2) * $N(2.1)),
     ($M(1.0) * $N(0.2) + $M(1.1) * $N(1.2) + $M(1.2) * $N(2.2))),
    (($M(2.0) * $N(0.0) + $M(2.1) * $N(1.0) + $M(2.2) * $N(2.0)),
     ($M(2.0) * $N(0.1) + $M(2.1) * $N(1.1) + $M(2.2) * $N(2.1)),
     ($M(2.0) * $N(0.2) + $M(2.1) * $N(1.2) + $M(2.2) * $N(2.2)))
)}
proc {matrix}echelle {{matrix}M; {double}k} {(
    ($M(0.0)*$k, $M(0.1)*$k, $M(0.2)*$k),
    ($M(1.0)*$k, $M(1.1)*$k, $M(1.2)*$k),
    ($M(2.0)*$k, $M(2.1)*$k, $M(2.2)*$k))}
proc {seg}inverse {{seg}S} {(($S(1.x), $S(1.y)), ($S(0.x), $S(0.y)))}
proc {v2f}demi {{v3}V} {($V(0)/3, -$V(2) + 1/2*$V(1))}
type def {-compact}v3f list(3).double(32)
proc {v2f}demi2 {{v3}V} {($V(0)/3, -$V(2) + 0.5*$V(1))}
proc {v3}de32 {{v3f}V} {($V(0)/3, $V(1), $V(2))}
proc {v3}divise {{v3}V; {double}d} {($V(0)/$d, $V(1)/$d, $V(2)/$d)}
proc {v3}deux {{v3}V} {($V(0), $V(1))}
proc {v3}hors {{v3}V} {($V(0), $V(1), $V(3))}
proc {v3}cmd {{v3}V} {($V(0), $V(1), [expr {$V(2)*2}])}
proc {v3}grand {{v3}V} {($V(0)*1e308*10, $V(1), $V(2))}

proc deux_fois {script} {
    set r1 [list [catch {uplevel 1 $script} m1] $m1]
    if {[lindex $r1 0] == 0} {lappend r1 [type get $m1] [::tcl::unsupported::storage $m1]}
    set ::env(TCL_TYPE_NOSTRAIGHT) 1
    set r2 [list [catch {uplevel 1 $script} m2] $m2]
    if {[lindex $r2 0] == 0} {lappend r2 [type get $m2] [::tcl::unsupported::storage $m2]}
    unset ::env(TCL_TYPE_NOSTRAIGHT)
    list [expr {$r1 eq $r2 ? "=" : "ÉCART"}] $r1 $r2
}
proc essai {nom script} {
    lassign [uplevel 1 [list deux_fois $script]] v r1 r2
    if {$v eq "="} {puts "  $nom : = $r1"} else {puts "  $nom : ÉCART\n    ligne droite : $r1\n    ordinaire    : $r2"}
}

expr {srand(159)}
set bad 0
for {set k 0} {$k < 300} {incr k} {
    set a [lmap i {0 1 2} {lmap j {0 1 2} {expr {(rand()-0.5)*10**int(rand()*8-3)}}}]
    set b [lmap i {0 1 2} {lmap j {0 1 2} {expr {(rand()-0.5)*10**int(rand()*8-3)}}}]
    set {matrix}A {*}$a
    set {matrix}B {*}$b
    if {[lindex [deux_fois {matmul@ari $A $B}] 0] ne "="} {incr bad}
    set kk [expr {rand()}]
    if {[lindex [deux_fois {echelle $A $kk}] 0] ne "="} {incr bad}
}
puts "300 paires au hasard : $bad écarts"
puts "  exemple : [lindex [deux_fois {matmul@ari $A $B}] 0]"

set {matrix}A {1 2 3} {4 5 6} {7 8 9}
set {matrix}B {1 0 2} {0 1 0} {3 0 1}
essai "produit" {matmul@ari $A $B}
essai "échelle" {echelle $A 0.5}
essai "échelle, k entier" {echelle $A 2}
essai "produits en cases" {inverse [type cast seg {{1 2} {3 4}}]}
essai "flottants 32 bits, 1/2" {demi [type cast v3 {1 2 3}]}
essai "flottants 32 bits, 0.5" {demi2 [type cast v3 {1 2 3}]}
essai "lu en 32 bits" {de32 [type cast v3f {1.1 2 3}]}
essai "division par zéro" {divise [type cast v3 {1 2 3}] 0.0}
essai "forme fausse" {deux [type cast v3 {1 2 3}]}
essai "rang hors de la liste" {hors [type cast v3 {1 2 3}]}
essai "une commande" {cmd [type cast v3 {1 2 3}]}
essai "dépassement" {grand [type cast v3 {1 2 3}]}
essai "liste ordinaire en argument" {matmul@ari {{1 2 3} {4 5 6} {7 8 9}} $B}

# une trace d'exécution voit le corps
set ::pas {}
trace add execution matmul@ari enterstep {apply {args {lappend ::pas [lindex $args 0 0]}}}
matmul@ari $A $B
trace remove execution matmul@ari enterstep {apply {args {lappend ::pas [lindex $args 0 0]}}}
puts "  trace enterstep : [llength $::pas] pas"

# le corps redéfini : le programme suit
proc {v3}f {{v3}V} {($V(0)+1, $V(1)+1, $V(2)+1)}
essai "f" {f [type cast v3 {1 2 3}]}
proc {v3}f {{v3}V} {($V(0)*2, $V(1)*2, $V(2)*2)}
essai "f redéfinie" {f [type cast v3 {1 2 3}]}

# v18m : l'affectation par tuples. ( MOTIF = $m ; … ; TUPLE ) : chaque nom du
# motif nomme une case du paramètre (a = m(0.0) …) ; il n'est jamais
# affecté, seulement lu dans le tuple rendu.
puts "== affectation par tuples"
proc {matrix}mmt {{matrix}m; {matrix}M} {(
  ((a,b,c),(d,e,f),(g,h,i)) = $m;
  ((A,B,C),(D,E,F),(G,H,I)) = $M;
  ((($a*$A+$b*$D+$c*$G), ($a*$B+$b*$E+$c*$H), ($a*$C+$b*$F+$c*$I)),
   (($d*$A+$e*$D+$f*$G), ($d*$B+$e*$E+$f*$H), ($d*$C+$e*$F+$f*$I)),
   (($g*$A+$h*$D+$i*$G), ($g*$B+$h*$E+$i*$H), ($g*$C+$h*$F+$i*$I)))
)}
proc {seg}inv2 {{seg}S} {( ((p,q),(r,s)) = $S; (($r, $s), ($p, $q)) )}
proc {matrix}mixte {{matrix}m; {double}k} {( ((a,b,c),(d,e,f),(g,h,i)) = $m;
  (($a*$k, $m(0.1), $c), ($d, $e*$k, $f), ($g, $h, $i*$k)) )}
proc {matrix}faux1 {{matrix}m} {( ((a,b),(d,e,f),(g,h,i)) = $m; (($a,$b,0.0),($d,$e,$f),($g,$h,$i)) )}
proc {matrix}faux2 {{matrix}m} {( ((m,b,c),(d,e,f),(g,h,i)) = $m; (($b,$b,$c),($d,$e,$f),($g,$h,$i)) )}
proc {matrix}faux3 {{matrix}m} {( x = $m(0.0) * 2.0; (($x,0.0,0.0),(0.0,0.0,0.0),(0.0,0.0,0.0)) )}
foreach p {mmt inv2 mixte faux1 faux2 faux3} {puts "  $p : [::tcl::unsupported::straight $p]"}
set {matrix}A {1 2 3} {4 5 6} {7 8 9}
set {matrix}B {1 0 2} {0 1 0} {3 0 1}
essai "produit par tuples" {mmt $A $B}
essai "le même que matmul@ari" {expr {[mmt $A $B] eq [matmul@ari $A $B]}}
essai "produits (champs x, y)" {inv2 [type cast seg {{1 2} {3 4}}]}
essai "noms et chemins mêlés" {mixte $A 0.5}
essai "motif d'une autre forme" {faux1 $A}
essai "un nom qui est un paramètre" {faux2 $A}
essai "une affectation scalaire" {faux3 $A}
set bad 0
for {set k 0} {$k < 200} {incr k} {
    set a [lmap i {0 1 2} {lmap j {0 1 2} {expr {(rand()-0.5)*10**int(rand()*8-3)}}}]
    set b [lmap i {0 1 2} {lmap j {0 1 2} {expr {(rand()-0.5)*10**int(rand()*8-3)}}}]
    set {matrix}A {*}$a
    set {matrix}B {*}$b
    if {[lindex [deux_fois {mmt $A $B}] 0] ne "="} {incr bad}
    if {[mmt $A $B] ne [matmul@ari $A $B]} {incr bad}
}
puts "  200 paires au hasard : $bad écarts"

# v18m : toute collection typée de forme fixe, même en objets : les entrées
# lues par leur chemin en rangs, le résultat en listes puis le même retour
# typé que le corps ordinaire.
puts "== collections typées en objets"
type def m3o list(3).list(3).double
type def mvar list.list(3).double
type def sego list(2).pt
proc {m3o}mo {{m3o}m; {m3o}M} [info body mmt]
proc {m3o}mx {{matrix}m; {m3o}M} [info body mmt]
proc {sego}invo {{sego}S} {( ((p,q),(r,s)) = $S; (($r, $s), ($p, $q)) )}
proc {pt}milieu {{sego}S} {( ($S(0.x) + $S(1.x)) / 2.0, ($S(0.y) + $S(1.y)) / 2.0 )}
proc {m3o}lignes {{mvar}V} {( ($V(0.0), $V(0.1), $V(0.2)), ($V(1.0)*2.0, $V(1.1), $V(1.2)), ($V(2.0), $V(2.1), $V(2.2)) )}
foreach p {mo mx invo milieu lignes} {puts "  $p : [::tcl::unsupported::straight $p]"}
set {m3o}Ao {1 2 3} {4 5 6} {7 8 9}
set {m3o}Bo {1 0 2} {0 1 0} {3 0 1}
set {matrix}A {1 2 3} {4 5 6} {7 8 9}
essai "objets × objets" {mo $Ao $Bo}
essai "cases × objets" {mx $A $Bo}
essai "produits en objets" {invo [type cast sego {{1 2} {3 4}}]}
essai "un produit rendu" {milieu [type cast sego {{1 2} {3 4}}]}
essai "liste de longueur libre" {lignes [type cast mvar {{1 2 3} {4 5 6} {7 8 9} {1 1 1}}]}
essai "liste trop courte" {lignes [type cast mvar {{1 2 3} {4 5 6}}]}
essai "entiers dans une liste typée double" {mo $Ao [type cast m3o {{1 0 2} {0 1 0} {3 0 1}}]}
set bad 0
for {set k 0} {$k < 200} {incr k} {
    set a [lmap i {0 1 2} {lmap j {0 1 2} {expr {(rand()-0.5)*10**int(rand()*8-3)}}}]
    set b [lmap i {0 1 2} {lmap j {0 1 2} {expr {(rand()-0.5)*10**int(rand()*8-3)}}}]
    set {m3o}X {*}$a
    set {m3o}Y {*}$b
    if {[lindex [deux_fois {mo $X $Y}] 0] ne "="} {incr bad}
}
puts "  200 paires au hasard (objets) : $bad écarts"

puts "== paramètres produits (champs nommés)"
type def cplxL {{double}re; {double}im}
type def ptL {{cplxL}a; {double}s}
type def mixL {{int}n; {double}x}
proc {cplxL}cmL {{cplxL}z; {cplxL}w} {( (a,b) = $z; (c,d) = $w; ($a*$c - $b*$d, $a*$d + $b*$c) )}
proc {cplxL}cnL {{ptL}p} {( ($p(a.re)*$p(s), $p(a.im)*$p(s)) )}
proc {cplxL}mxL {{mixL}m} {( ($m(x)*2.0, $m(x)) )}
set {cplxL}Z 0.3 0.4; set {cplxL}W 0.5 -0.2
puts "  [cmL $Z $W] : [lrange [::tcl::unsupported::straight cmL] 0 0]"
set {ptL}P {0.5 1.5} 2.0
puts "  [cnL $P] : [lrange [::tcl::unsupported::straight cnL] 0 0]"
set {mixL}M 3 1.25
puts "  [mxL $M] : [lrange [::tcl::unsupported::straight mxL] 0 0]"
puts "  [cmL {1 2} {3 4}]"
puts "  [catch {cmL {1 x} {3 4}} e] $e"
