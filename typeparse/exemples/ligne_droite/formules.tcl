# Formules des livres, en ligne droite (TIP 764, v18m) et en Tcl ordinaire.
#
# Chaque calcul est écrit deux fois avec les mêmes opérations, dans le même
# ordre : une procédure typée dont le corps est un tuple (les paramètres
# recueillis par affectation par tuples), et la même chose en Tcl
# ordinaire (lassign, expr, list). Les résultats doivent être identiques au
# bit près ; on compare ensuite les temps : Tcl ordinaire, procédure typée
# sans ligne droite (TCL_TYPE_NOSTRAIGHT), procédure typée en ligne droite.
#
#   tclsh formules.tcl

# --- les types ---------------------------------------------------------
type def cplx {{double}re; {double}im}
type def {-compact}quat list(4).double                  ;# (w, x, y, z)
type def {-compact}vec3 list(3).double
type def {-compact}mat3 list(3).list(3).double
type def {-compact}inv4 list(4).double                  ;# I1 I2 I3 von Mises

# --- 1. nombres complexes ----------------------------------------------
proc {cplx}cmul {{cplx}z; {cplx}w} {( (a,b) = $z; (c,d) = $w;
    ($a*$c - $b*$d, $a*$d + $b*$c) )}
proc cmul_tcl {z w} {
    lassign $z a b; lassign $w c d
    list [expr {$a*$c - $b*$d}] [expr {$a*$d + $b*$c}]
}
proc {cplx}cdiv {{cplx}z; {cplx}w} {( (a,b) = $z; (c,d) = $w;
    (($a*$c + $b*$d) / ($c*$c + $d*$d), ($b*$c - $a*$d) / ($c*$c + $d*$d)) )}
proc cdiv_tcl {z w} {
    lassign $z a b; lassign $w c d
    list [expr {($a*$c + $b*$d) / ($c*$c + $d*$d)}] [expr {($b*$c - $a*$d) / ($c*$c + $d*$d)}]
}

# --- 2. quaternions ----------------------------------------------------
# produit de Hamilton
proc {quat}qmul {{quat}p; {quat}q} {( (a,b,c,d) = $p; (e,f,g,h) = $q;
    ($a*$e - $b*$f - $c*$g - $d*$h,
     $a*$f + $b*$e + $c*$h - $d*$g,
     $a*$g - $b*$h + $c*$e + $d*$f,
     $a*$h + $b*$g - $c*$f + $d*$e) )}
proc qmul_tcl {p q} {
    lassign $p a b c d; lassign $q e f g h
    list [expr {$a*$e - $b*$f - $c*$g - $d*$h}] \
	 [expr {$a*$f + $b*$e + $c*$h - $d*$g}] \
	 [expr {$a*$g - $b*$h + $c*$e + $d*$f}] \
	 [expr {$a*$h + $b*$g - $c*$f + $d*$e}]
}
# la matrice de rotation d'un quaternion unitaire
proc {mat3}qrot {{quat}q} {( (w,x,y,z) = $q;
    ((1.0 - 2.0*($y*$y + $z*$z), 2.0*($x*$y - $z*$w),       2.0*($x*$z + $y*$w)),
     (2.0*($x*$y + $z*$w),       1.0 - 2.0*($x*$x + $z*$z), 2.0*($y*$z - $x*$w)),
     (2.0*($x*$z - $y*$w),       2.0*($y*$z + $x*$w),       1.0 - 2.0*($x*$x + $y*$y))) )}
proc qrot_tcl {q} {
    lassign $q w x y z
    list [list [expr {1.0 - 2.0*($y*$y + $z*$z)}] [expr {2.0*($x*$y - $z*$w)}] [expr {2.0*($x*$z + $y*$w)}]] \
	 [list [expr {2.0*($x*$y + $z*$w)}] [expr {1.0 - 2.0*($x*$x + $z*$z)}] [expr {2.0*($y*$z - $x*$w)}]] \
	 [list [expr {2.0*($x*$z - $y*$w)}] [expr {2.0*($y*$z + $x*$w)}] [expr {1.0 - 2.0*($x*$x + $y*$y)}]]
}

# --- 3. matrices 3×3 ---------------------------------------------------
# l'inverse par la comatrice (le déterminant développé dans chaque terme,
# comme dans le livre : pas de variable intermédiaire)
proc {mat3}inv3 {{mat3}m} {( ((a,b,c),(d,e,f),(g,h,i)) = $m;
    ((($e*$i - $f*$h) / ($a*($e*$i - $f*$h) - $b*($d*$i - $f*$g) + $c*($d*$h - $e*$g)),
      ($c*$h - $b*$i) / ($a*($e*$i - $f*$h) - $b*($d*$i - $f*$g) + $c*($d*$h - $e*$g)),
      ($b*$f - $c*$e) / ($a*($e*$i - $f*$h) - $b*($d*$i - $f*$g) + $c*($d*$h - $e*$g))),
     (($f*$g - $d*$i) / ($a*($e*$i - $f*$h) - $b*($d*$i - $f*$g) + $c*($d*$h - $e*$g)),
      ($a*$i - $c*$g) / ($a*($e*$i - $f*$h) - $b*($d*$i - $f*$g) + $c*($d*$h - $e*$g)),
      ($c*$d - $a*$f) / ($a*($e*$i - $f*$h) - $b*($d*$i - $f*$g) + $c*($d*$h - $e*$g))),
     (($d*$h - $e*$g) / ($a*($e*$i - $f*$h) - $b*($d*$i - $f*$g) + $c*($d*$h - $e*$g)),
      ($b*$g - $a*$h) / ($a*($e*$i - $f*$h) - $b*($d*$i - $f*$g) + $c*($d*$h - $e*$g)),
      ($a*$e - $b*$d) / ($a*($e*$i - $f*$h) - $b*($d*$i - $f*$g) + $c*($d*$h - $e*$g)))) )}
# la même, le déterminant nommé : un renommage, pas une variable
proc {mat3}inv3n {{mat3}m} {( ((a,b,c),(d,e,f),(g,h,i)) = $m;
    det = $a*($e*$i - $f*$h) - $b*($d*$i - $f*$g) + $c*($d*$h - $e*$g);
    ((($e*$i - $f*$h) / $det, ($c*$h - $b*$i) / $det, ($b*$f - $c*$e) / $det),
     (($f*$g - $d*$i) / $det, ($a*$i - $c*$g) / $det, ($c*$d - $a*$f) / $det),
     (($d*$h - $e*$g) / $det, ($b*$g - $a*$h) / $det, ($a*$e - $b*$d) / $det)) )}
proc inv3_tcl {m} {
    lassign $m r0 r1 r2; lassign $r0 a b c; lassign $r1 d e f; lassign $r2 g h i
    set det [expr {$a*($e*$i - $f*$h) - $b*($d*$i - $f*$g) + $c*($d*$h - $e*$g)}]
    list [list [expr {($e*$i - $f*$h) / $det}] [expr {($c*$h - $b*$i) / $det}] [expr {($b*$f - $c*$e) / $det}]] \
	 [list [expr {($f*$g - $d*$i) / $det}] [expr {($a*$i - $c*$g) / $det}] [expr {($c*$d - $a*$f) / $det}]] \
	 [list [expr {($d*$h - $e*$g) / $det}] [expr {($b*$g - $a*$h) / $det}] [expr {($a*$e - $b*$d) / $det}]]
}

# l'inverse par les produits vectoriels des lignes (adj(M) a pour colonnes
# r1×r2, r2×r0, r0×r1 ; det = r0·(r1×r2)) : cross et dot sont des
# procédures typées, développées dans la ligne droite de inv3x
type def {-compact}mat3v list(3).vec3
proc {vec3}cross {{vec3}u; {vec3}v} {( (a,b,c) = $u; (d,e,f) = $v;
    ($b*$f - $c*$e, $c*$d - $a*$f, $a*$e - $b*$d) )}
proc {double}dot {{vec3}u; {vec3}v} {( (a,b,c) = $u; (d,e,f) = $v; $a*$d + $b*$e + $c*$f )}
proc {mat3}inv3x {{mat3v}m} {( (r0, r1, r2) = $m;
    ((A,B,C), (D,E,F), (G,H,I)) = ([cross $r1 $r2], [cross $r2 $r0], [cross $r0 $r1]);
    det = [dot $r0 [cross $r1 $r2]];
    (($A/$det, $D/$det, $G/$det), ($B/$det, $E/$det, $H/$det), ($C/$det, $F/$det, $I/$det)) )}
proc cross_tcl {u v} {
    lassign $u a b c; lassign $v d e f
    list [expr {$b*$f - $c*$e}] [expr {$c*$d - $a*$f}] [expr {$a*$e - $b*$d}]
}
proc dot_tcl {u v} {
    lassign $u a b c; lassign $v d e f
    expr {$a*$d + $b*$e + $c*$f}
}
proc inv3x_tcl {m} {
    lassign $m r0 r1 r2
    lassign [cross_tcl $r1 $r2] A B C
    lassign [cross_tcl $r2 $r0] D E F
    lassign [cross_tcl $r0 $r1] G H I
    set det [dot_tcl $r0 [cross_tcl $r1 $r2]]
    list [list [expr {$A/$det}] [expr {$D/$det}] [expr {$G/$det}]] \
	 [list [expr {$B/$det}] [expr {$E/$det}] [expr {$H/$det}]] \
	 [list [expr {$C/$det}] [expr {$F/$det}] [expr {$I/$det}]]
}

# --- 4. déformation d'un solide ----------------------------------------
# F : le gradient de la transformation (un point du solide). La déformation
# de Green-Lagrange E = (Fᵀ F - I) / 2.
proc {mat3}green {{mat3}F} {( ((a,b,c),(d,e,f),(g,h,i)) = $F;
    ((0.5*($a*$a + $d*$d + $g*$g - 1.0), 0.5*($a*$b + $d*$e + $g*$h),       0.5*($a*$c + $d*$f + $g*$i)),
     (0.5*($b*$a + $e*$d + $h*$g),       0.5*($b*$b + $e*$e + $h*$h - 1.0), 0.5*($b*$c + $e*$f + $h*$i)),
     (0.5*($c*$a + $f*$d + $i*$g),       0.5*($c*$b + $f*$e + $i*$h),       0.5*($c*$c + $f*$f + $i*$i - 1.0))) )}
proc green_tcl {F} {
    lassign $F r0 r1 r2; lassign $r0 a b c; lassign $r1 d e f; lassign $r2 g h i
    list [list [expr {0.5*($a*$a + $d*$d + $g*$g - 1.0)}] [expr {0.5*($a*$b + $d*$e + $g*$h)}] [expr {0.5*($a*$c + $d*$f + $g*$i)}]] \
	 [list [expr {0.5*($b*$a + $e*$d + $h*$g)}] [expr {0.5*($b*$b + $e*$e + $h*$h - 1.0)}] [expr {0.5*($b*$c + $e*$f + $h*$i)}]] \
	 [list [expr {0.5*($c*$a + $f*$d + $i*$g)}] [expr {0.5*($c*$b + $f*$e + $i*$h)}] [expr {0.5*($c*$c + $f*$f + $i*$i - 1.0)}]]
}
# la loi de Hooke (matériau isotrope, Saint-Venant-Kirchhoff) :
# S = λ tr(E) I + 2 μ E, avec λ, μ les coefficients de Lamé
proc {mat3}hooke {{mat3}E; {double}lambda; {double}mu} {( ((a,b,c),(d,e,f),(g,h,i)) = $E;
    (($lambda*($a + $e + $i) + 2.0*$mu*$a, 2.0*$mu*$b, 2.0*$mu*$c),
     (2.0*$mu*$d, $lambda*($a + $e + $i) + 2.0*$mu*$e, 2.0*$mu*$f),
     (2.0*$mu*$g, 2.0*$mu*$h, $lambda*($a + $e + $i) + 2.0*$mu*$i)) )}
proc hooke_tcl {E lambda mu} {
    lassign $E r0 r1 r2; lassign $r0 a b c; lassign $r1 d e f; lassign $r2 g h i
    set tr [expr {$lambda*($a + $e + $i)}]
    list [list [expr {$tr + 2.0*$mu*$a}] [expr {2.0*$mu*$b}] [expr {2.0*$mu*$c}]] \
	 [list [expr {2.0*$mu*$d}] [expr {$tr + 2.0*$mu*$e}] [expr {2.0*$mu*$f}]] \
	 [list [expr {2.0*$mu*$g}] [expr {2.0*$mu*$h}] [expr {$tr + 2.0*$mu*$i}]]
}
# les invariants de la contrainte, et la contrainte équivalente de von Mises
proc {inv4}invariants {{mat3}S} {( ((a,b,c),(d,e,f),(g,h,i)) = $S;
    ($a + $e + $i,
     $a*$e + $e*$i + $i*$a - $b*$d - $f*$h - $c*$g,
     $a*($e*$i - $f*$h) - $b*($d*$i - $f*$g) + $c*($d*$h - $e*$g),
     sqrt(0.5*(($a - $e)*($a - $e) + ($e - $i)*($e - $i) + ($i - $a)*($i - $a))
          + 3.0*($b*$b + $f*$f + $c*$c))) )}
proc invariants_tcl {S} {
    lassign $S r0 r1 r2; lassign $r0 a b c; lassign $r1 d e f; lassign $r2 g h i
    list [expr {$a + $e + $i}] \
	 [expr {$a*$e + $e*$i + $i*$a - $b*$d - $f*$h - $c*$g}] \
	 [expr {$a*($e*$i - $f*$h) - $b*($d*$i - $f*$g) + $c*($d*$h - $e*$g)}] \
	 [expr {sqrt(0.5*(($a - $e)*($a - $e) + ($e - $i)*($e - $i) + ($i - $a)*($i - $a))
		 + 3.0*($b*$b + $f*$f + $c*$c))}]
}

# --- les essais --------------------------------------------------------
expr {srand(764)}
proc alea {} {expr {round((rand() - 0.5) * 2000) / 1000.0}}
proc best {cmd} {
    set b 1e9
    for {set k 0} {$k < 5} {incr k} {
	set t [lindex [uplevel #0 [list timerate $cmd 200]] 0]
	if {$t < $b} {set b $t}
    }
    set b
}
proc compare {nom typed ordinary} {
    set r1 [uplevel #0 $typed]
    set r2 [uplevel #0 $ordinary]
    set ::env(TCL_TYPE_NOSTRAIGHT) 1
    set t0 [best $typed]
    unset ::env(TCL_TYPE_NOSTRAIGHT)
    set t1 [best $typed]
    set to [best $ordinary]
    set p [lindex $typed 0]
    puts [format "  %-34s %-3s %6.2f µs  %6.2f µs  %6.2f µs   ×%.1f   %s" $nom \
	[expr {$r1 eq $r2 ? "=" : "≠"}] $to $t0 $t1 [expr {$to / $t1}] \
	[expr {[lindex [::tcl::unsupported::straight $p] 0] ? "" : "(pas en ligne droite)"}]]
}

set z [list [alea] [alea]]; set w [list [alea] [alea]]
set {cplx}Z {*}$z
set {cplx}W {*}$w
set q0 [list [alea] [alea] [alea] [alea]]
set n [expr {sqrt([::tcl::mathop::+ {*}[lmap c $q0 {expr {$c*$c}}]])}]
set q [lmap c $q0 {expr {$c / $n}}]
set p [list [alea] [alea] [alea] [alea]]
set {quat}Q {*}$q
set {quat}P {*}$p
set m [list [list 2.0 [alea] [alea]] [list [alea] 3.0 [alea]] [list [alea] [alea] 1.5]]
set {mat3}M {*}$m
# un gradient de déformation : une petite rotation et un étirement
set f [list [list 1.02 0.01 [alea]] [list -0.03 0.97 0.02] [list 0.005 [alea] 1.01]]
set {mat3}F {*}$f
set lambda 121.15e3; set mu 80.77e3       ;# un acier, en MPa

puts [format "  %-34s %-3s %9s  %9s  %9s   %s" "" "" "ordinaire" "typé" "ligne dr." "gain"]
compare "complexes : produit"            {cmul $Z $W}  {cmul_tcl $z $w}
compare "complexes : quotient"           {cdiv $Z $W}  {cdiv_tcl $z $w}
compare "quaternions : produit"          {qmul $P $Q}  {qmul_tcl $p $q}
compare "quaternion → matrice de rotation" {qrot $Q}    {qrot_tcl $q}
compare "matrice 3×3 : inverse"          {inv3 $M}     {inv3_tcl $m}
compare "matrice 3×3 : inverse, det nommé" {inv3n $M}  {inv3_tcl $m}
set {mat3v}MV {*}$m
compare "matrice 3×3 : inverse, cross, dot"  {inv3x $MV}  {inv3x_tcl $m}
compare "solide : déformation de Green"  {green $F}    {green_tcl $f}
set {mat3}E {*}[green_tcl $f]
set e [green_tcl $f]
compare "solide : loi de Hooke"          {hooke $E $lambda $mu} {hooke_tcl $e $lambda $mu}
set {mat3}S {*}[hooke_tcl $e $lambda $mu]
set s [hooke_tcl $e $lambda $mu]
compare "solide : invariants, von Mises" {invariants $S} {invariants_tcl $s}

# --- une chaîne : 1 000 points d'un solide déformé ---------------------
# pour chaque point : F → E (Green) → S (Hooke) → von Mises ; on garde le
# maximum
set Fs {}
for {set k 0} {$k < 1000} {incr k} {
    lappend Fs [list [list [expr {1.0 + [alea]/50}] [expr {[alea]/50}] [expr {[alea]/50}]] \
		     [list [expr {[alea]/50}] [expr {1.0 + [alea]/50}] [expr {[alea]/50}]] \
		     [list [expr {[alea]/50}] [expr {[alea]/50}] [expr {1.0 + [alea]/50}]]]
}
proc chaine_tcl {Fs lambda mu} {
    set max 0.0
    foreach F $Fs {
	set vm [lindex [invariants_tcl [hooke_tcl [green_tcl $F] $lambda $mu]] 3]
	if {$vm > $max} {set max $vm}
    }
    set max
}
proc chaine {Fs lambda mu} {
    set max 0.0
    foreach F $Fs {
	set {mat3}G {*}$F
	set vm [lindex [invariants [hooke [green $G] $lambda $mu]] 3]
	if {$vm > $max} {set max $vm}
    }
    set max
}
# la même chaîne en une seule procédure : green, hooke et invariants y sont
# développées, une ligne droite par point
proc {double}vonmises {{mat3}F; {double}lambda; {double}mu} {(
    s = [invariants [hooke [green $F] $lambda $mu]]; $s(3) )}
proc chaine1 {Fs lambda mu} {
    set max 0.0
    foreach F $Fs {
	set {mat3}G {*}$F
	set vm [vonmises $G $lambda $mu]
	if {$vm > $max} {set max $vm}
    }
    set max
}
set r1 [chaine $Fs $lambda $mu]; set r2 [chaine_tcl $Fs $lambda $mu]
set to [lindex [timerate {chaine_tcl $Fs $lambda $mu} 2000] 0]
set ::env(TCL_TYPE_NOSTRAIGHT) 1
set t0 [lindex [timerate {chaine $Fs $lambda $mu} 2000] 0]
unset ::env(TCL_TYPE_NOSTRAIGHT)
set t1 [lindex [timerate {chaine $Fs $lambda $mu} 2000] 0]
puts [format "\n  1 000 points, F → E → S → von Mises : %s max %.1f MPa\n  ordinaire %.0f µs, typé %.0f µs, ligne droite %.0f µs (×%.1f)" \
    [expr {$r1 eq $r2 ? "=" : "≠"}] $r1 $to $t0 $t1 [expr {$to / $t1}]]
# la même, vectorisée : lmap sur une collection typée de matrices, dont le
# corps appelle vonmises ; son graphe est calculé par blocs d'éléments, sans
# appel par point
type def mat3s list.mat3
proc chaine2 {FT lambda mu} {
    tcl::mathfunc::max {*}[lmap F $FT {vonmises $F $lambda $mu}]
}
set {mat3s}FT {*}$Fs
set r3 [chaine1 $Fs $lambda $mu]
set t2 [lindex [timerate {chaine1 $Fs $lambda $mu} 2000] 0]
puts [format "  en une procédure (green, hooke, invariants développées : %s) : %s, %.0f µs (×%.1f)" \
    [lrange [::tcl::unsupported::straight vonmises] 7 end] [expr {$r3 eq $r2 ? "=" : "≠"}] $t2 [expr {$to / $t2}]]
set r4 [chaine2 $FT $lambda $mu]
set t3 [lindex [timerate {chaine2 $FT $lambda $mu} 2000] 0]
set tc [lindex [timerate {set {mat3s}FT2 {*}$Fs} 2000] 0]
puts [format "  vectorisée (lmap F \$FT {vonmises \$F …}) : %s, %.0f µs (×%.1f) ;\n    (la collection typée faite une fois : %.0f µs)" \
    [expr {$r4 == $r2 ? "=" : "≠"}] $t3 [expr {$to / $t3}] $tc]
# v18n : le corps de lmap est lui-même un graphe : des procédures développées
# (ici toute la chaîne, sans procédure qui l'enveloppe), de l'arithmétique, une
# valeur lue une fois (sy, la limite élastique) ; calculé par blocs
proc chaine3 {FT lambda mu sy} {
    lmap F $FT {( [vonmises $F $lambda $mu] / $sy )}
}
proc chaine4 {FT lambda mu} {
    lmap F $FT {invariants [hooke [green $F] $lambda $mu]}
}
set sy 250.0
set r5 [chaine3 $FT $lambda $mu $sy]; set l5 [::tcl::unsupported::veclast]
set ::env(TCL_TYPE_NOVECLOOP) 1
set r5o [chaine3 $FT $lambda $mu $sy]
set t5o [lindex [timerate {chaine3 $FT $lambda $mu $sy} 2000] 0]
set r6o [chaine4 $FT $lambda $mu]
set t6o [lindex [timerate {chaine4 $FT $lambda $mu} 2000] 0]
unset ::env(TCL_TYPE_NOVECLOOP)
set t5 [lindex [timerate {chaine3 $FT $lambda $mu $sy} 2000] 0]
set r6 [chaine4 $FT $lambda $mu]; set l6 [::tcl::unsupported::veclast]
set t6 [lindex [timerate {chaine4 $FT $lambda $mu} 2000] 0]
puts [format "  graphe du corps (lmap F \$FT {( \[vonmises \$F …\] / \$sy )}, voie %s) : %s, %.0f µs contre %.0f µs en boucle (×%.1f)" \
    $l5 [expr {$r5 eq $r5o ? "=" : "≠"}] $t5 $t5o [expr {$t5o / $t5}]]
puts [format "  graphe du corps (lmap F \$FT {invariants \[hooke \[green \$F\] …\]}, voie %s) : %s, %.0f µs contre %.0f µs en boucle (×%.1f)" \
    $l6 [expr {$r6 eq $r6o ? "=" : "≠"}] $t6 $t6o [expr {$t6o / $t6}]]
