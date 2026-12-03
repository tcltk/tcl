# v18m : $M(i.j) dans une expression, sur une liste en cases. Le chemin
# suivi dans la disposition est gardé (par fil, par objet d'index, vérifié
# par le texte et la disposition) ; seul le rang, en chiffres, est revu
# contre la longueur à chaque lecture. Les lectures gardées doivent rendre
# exactement ce que rend lindex, quelles que soient la matrice, sa
# longueur, ses écritures, et le type (même texte de chemin, autre type).
type def {-compact}m3 list(3).list(3).double
type def {-compact}mi list.list(2).int(s,16)
type def point {{double}x; {double}y}
type def {-compact}pts list.point

proc lit3 {{m3}M} {expr {$M(0.0) + 10*$M(1.1) + 100*$M(2.2) + $M(0.2)*$M(2.0)}}
proc litL {L} {expr {$L(0.1) - $L(2.0)}}
proc litP {P} {expr {$P(1.x) * $P(2.y)}}
proc attendu3 {M} {expr {[lindex $M 0 0] + 10*[lindex $M 1 1] + 100*[lindex $M 2 2] + [lindex $M 0 2]*[lindex $M 2 0]}}

expr {srand(158)}
set bad 0
for {set k 0} {$k < 200} {incr k} {
    set r [lmap i {0 1 2} {lmap j {0 1 2} {expr {round(rand()*100)/4.0}}}]
    set {m3}M {*}$r
    if {[lit3 $M] != [attendu3 $r]} {incr bad; puts "écart m3 $r"}
}
puts "m3 : 200 matrices, $bad écarts"

# même texte de chemin, autre disposition (entiers 16 bits) et longueurs
foreach n {3 5 2} {
    set l [lmap i [lseq $n] {list [expr {$i*7-20}] [expr {$i*3}]}]
    set L [type cast mi $l]
    puts "mi n=$n : [catch {litL $L} m] $m (attendu [catch {expr {[lindex $l 0 1] - [lindex $l 2 0]}} a] $a)"
}

# écriture puis relecture
set {m3}W {1 2 3} {4 5 6} {7 8 9}
puts "avant : [lit3 $W]"
set W(2.2) 0.5
set W(0.0) -1
puts "après : [lit3 $W] (attendu [attendu3 $W])"

# champs nommés d'un produit en cases
set P [type cast pts {{1 2} {3 4} {5 6}}]
puts "pts : [litP $P]"
set P [type cast pts {{1 2} {3.5 4}}]
puts "pts court : [catch {litP $P} m] $m"

# un lot de matrices : les vues (non gardées) donnent le même résultat
type def {-compact}lot list.m3
set lot [type cast lot [list {{1 2 3} {4 5 6} {7 8 9}} {{9 8 7} {6 5 4} {3 2 1}}]]
foreach M $lot {puts "lot : [lit3 $M]"}
