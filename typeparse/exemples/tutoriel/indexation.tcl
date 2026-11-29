# Traduction en types de la page « A better way to do indexation » (FM,
# https://wiki.tcl-lang.org/page/A+better+way+to+do+indexation, août 2026) :
# la même matrice 3x3, les mêmes chemins, mais le conteneur a un type, et
# c'est lui qui dit ce qu'est chaque mot (champ, clé, indice).

proc montre {script} {
    if {[catch {uplevel 1 $script} r]} {set r "ERREUR : $r"}
    puts [format "%-46s -> %s" $script $r]
}

# ---- 1. La donnée : un produit de produits, plutôt qu'un dict de dicts
type def ligne {{int}c0; {int}c1; {int}c2}
type def mat3  {{ligne}r0; {ligne}r1; {ligne}r2}

set {mat3}L(r0.(c0,c1,c2),r1.(c0,c1,c2),r2.(c0,c1,c2)) 1 2 3 4 5 6 7 8 9

puts "== 2. Lecture (les exemples de la page)"
montre {set L(r0.c0)}
montre {set L(r0.(c0,c1))}
montre {set L((r0,r1,r2).c0)}
montre {set L((r0,r1).(c0,c1))}
montre {set L(r0.c0,r1.c1,r2.c2)}
montre {set L(r0.(c0,c1),r1.(c1,c2))}
montre {set L((r0,r1).c0,(r0,r1).c2)}
montre {set L((r0,r1).(c0,c1),(r1,r2).(c1,c2))}
montre {set L(r0,r1,r2)}
# l'exemple 13 de la page : une valeur substituée est une feuille, jamais
# relue comme chemin ; * déplie une liste
set rows {r0 r1 r2}
montre {set L((*$rows).c0,(*$rows).c1,(*$rows).c2)}
montre {set rows "r0,r1"; set L($rows)}

puts "== 3. Les étiquettes : construire en lisant (la transposée)"
montre {set L("c0",("r0",r0.c0,"r1",r1.c0,"r2",r2.c0),"c1",("r0",r0.c1,"r1",r1.c1,"r2",r2.c1))}

puts "== 4. Ce que le type ajoute"
montre {set L(r0.c3)}
montre {set L(r3)}
montre {set L(r0.c0) abc}
montre {set L((r0,r1).(c0,c1)) 10 20 40 50; set L((r0,r1).(c0,c1))}
montre {set L(r1) {4 5}}
montre {type get $L(r1)}

puts "== 5. Listes, dicts : le conteneur décide (la question de nem)"
type def noeud {{string}lexeme; {int}left; {int}right}
set {list.noeud}N {START -1 1} {DOT 0 2} {COMMA 1 -1}
montre {set N(0:end.lexeme)}
montre {set N(1.(left,right))}
montre {set N((1,2).lexeme)}
montre {set N(*0:1,*2:2)}
set {dict.string}D 1 un 2 deux
montre {set D(1)}
montre {set D('1',2)}
montre {set N(end)}
montre {set N(end+1) {PLUS 2 -1}; set N(end.lexeme)}
montre {set N(1.left) x}

puts "== 6. La bibliothèque vecteur/matrice de la page, en types"
type def colonne {{double}r0; {double}r1; {double}r2}
type def rangee  {{double}c0; {double}c1; {double}c2}
type def matrice {{rangee}r0; {rangee}r1; {rangee}r2}

proc {rangee}transpose {{colonne}V} {
    set {rangee}R {*}$V(r0,r1,r2)    ;# trois valeurs : r0,r1,r2 deviennent c0,c1,c2
}
proc {double}scalaire {{rangee}U; {colonne}V} {
    set s 0.0
    foreach a $U(c0,c1,c2) b $V(r0,r1,r2) { set s [expr {$s + $a*$b}] }
    return $s
}
proc {colonne}vectoriel {{colonne}U; {colonne}V} {
    lassign $U(r0,r1,r2) a1 a2 a3
    lassign $V(r0,r1,r2) b1 b2 b3
    list [expr {$a2*$b3 - $a3*$b2}] [expr {$a3*$b1 - $a1*$b3}] [expr {$a1*$b2 - $a2*$b1}]
}
proc {matrice}tensoriel {{colonne}U; {rangee}V} {
    lmap r {r0 r1 r2} { lmap c {c0 c1 c2} { expr {$U($r) * $V($c)} } }
}
proc colonnes {{matrice}M} { lmap c {c0 c1 c2} { set M((r0,r1,r2).$c) } }

set {colonne}u 1 2 3
set {colonne}v 4 5 6
montre {transpose $u}
montre {type get [transpose $u]}
montre {scalaire [transpose $u] $v}
montre {vectoriel $u $v}
set M [tensoriel $u [transpose $v]]
montre {type get $M}
montre {set M(r1.c2)}
montre {set M((r0,r1,r2).(c0,c1,c2))}
montre {colonnes $M}
montre {scalaire $u $v}                    ;# une colonne n'est pas une rangée
montre {vectoriel $u {1 2}}
