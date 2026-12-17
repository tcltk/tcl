# t193 — une valeur typée est un certificat : une valeur déjà certifiée du type
# attendu n'est pas revérifiée. Une liste chaînée faite cellule par cellule
# devient linéaire (elle revérifiait toute sa queue à chaque cellule, et
# écrivait le texte de la queue pour la comparer à "fin").
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }
    if {[string length $r] > 90} { set r "[string range $r 0 59]…[string range $r end-29 end]" }
    puts [format "%-40s %s" $label $r]
}
catch {type forget cellule}
type def cellule { "fin" | { {dict}data; {cellule}next }cell }

set {cellule}c fin
for {set i 0} {$i < 3000} {incr i} { set {cellule}c [list [list k $i] $c] }
t {3000 cellules, typées une à une}      {type get $c}
t {la tête}                              {set c(cell.data)}
t {la deuxième}                          {set c(cell.next.cell.data)}
set n 0; set x $c
while {$x ne "fin"} { incr n; set x $x(cell.next) }
t {parcours}                             {set n}

t {la variante imposée reste vérifiée}   {set {cellule/fin}f $c}
t {une queue fausse est refusée}         {set {cellule}e [list {a 1} [list {b 2} 42]]}
set {cellule}u [list {a 1} fin]
t {la même valeur, un autre type}        {catch {type forget autre}; type def autre { "fin" | { {dict}data; {autre}next }cell }; set {autre}v $u; type get $v}
