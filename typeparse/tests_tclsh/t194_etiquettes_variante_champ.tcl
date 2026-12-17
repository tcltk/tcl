# t194 — {/variante/champ}valeur : le champ d'une variante produit d'une somme,
# comme set {S/v}x {/champ}valeur (17 décembre). Avant : les étiquettes
# restaient dans les champs, et la valeur ne pouvait plus être rangée.
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }
    puts [format "%-36s %s" $label $r]
}
catch {type forget S194}
type def S194 { "nil" | {{string}a; {int}b ?= 7}c | {{int}z}d }
t {deux champs}                    {set {S194}s {/c/a}x {/c/b}2; list $s [type get $s]}
t {un champ, l'autre au défaut}    {set {S194}s {/c/a}x; list $s [type get $s]}
t {ordre libre}                    {set {S194}s {/c/b}3 {/c/a}y; list $s [type get $s]}
t {les champs se relisent}         {set {S194}s {/c/a}x {/c/b}2; list [lindex $s 0] [lindex $s 1]}
t {deux variantes : refusé}        {set {S194}s {/c/a}x {/d/z}2}
t {champ inconnu : refusé}         {set {S194}s {/c/q}x}
t {valeur refusée par le champ}    {set {S194}s {/c/a}x {/c/b}deux}
t {la forme S/v, inchangée}        {set {S194/c}s {/a}x {/b}2; type get $s}

puts "-- une cellule à lien"
catch {type forget L194}
type def L194 { "Fin" | { {list}data; {var.L194}next }cell }
set {L194}FIN Fin
set {L194}B [list b FIN]
t {le lien par étiquette}          {set {L194}A {/cell/data}a {/cell/next}B; set A}
t {le lien se suit}                {set A(cell.next.cell.data)}
