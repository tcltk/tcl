# t198 — type fold S/v NEXT ITEMS TAIL ?-into NS? (17 décembre, TIP 6 par
# lots) : l'inverse de type unfold ; une chaîne bâtie en un appel C, en
# valeur ou en cellules-variables (-into). Et x is S/v, plus direct.
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }
    if {[string length $r] > 100} { set r "[string range $r 0 99]…" }
    puts [format "%-40s %s" $label $r]
}
set here [file dirname [info script]]
source [file join $here .. exemples linklist pointeurs.tcl]
source [file join $here .. exemples linklist linklist.tcl]

puts "-- en valeur"
t {trois cellules}                       {set v [type fold linkCell/cell next {{k 1} {k 2} {k 3}} fin]; list $v [type get $v]}
t {aller-retour avec unfold}             {type unfold $v cell.next cell.data}
t {devant une queue existante}           {type unfold [type fold linkCell/cell next {{k 0}} $v] cell.next cell.data}
t {aucun élément : la queue}             {type fold linkCell/cell next {} fin}
t {un élément refusé}                    {type fold linkCell/cell next {{k 1} {a b c}} fin}
t {une queue refusée}                    {type fold linkCell/cell next {{k 1}} 42}
t {un champ inconnu}                     {type fold linkCell/cell suite {{k 1}} fin}
t {pas une variante produit}             {type fold linkCell/fin next {} fin}

puts "-- en cellules-variables (-into)"
set P [plist new]
set h [type fold plink/cell next {a b c} {&}${P}::FIN -into $P]
t {la tête est un lien}                  {type get $h}
t {aller-retour avec unfold}             {type unfold $h cell.next cell.data}
t {le compteur de l'arène}               {set ${P}::id}
t {les cellules sont typées}             {set ${P}::c1 42}
t {une queue sans {&}}                   {type fold plink/cell next {a} ${P}::FIN -into $P}

puts "-- les paquets"
set Q [plist new]
plist prepend $Q c d
plist prepend $Q a b
t {plist prepend, plusieurs}             {type unfold [plist first $Q] cell.next cell.data}
plist insertAfter $Q [plist first $Q] x y
t {plist insertAfter, plusieurs}         {type unfold [plist first $Q] cell.next cell.data}
linklist new H
linklist append H {k 1} {k 2}
linklist insert H 1 {k 1.5}
t {linklist (type fold dedans)}          {type unfold $H(first) cell.next cell.data}

puts "-- x is S/v"
set {linkCell}c fin
t {la fin}                               {expr {c is linkCell/fin}}
set c $v
t {une cellule}                          {list [expr {c is linkCell/cell}] [expr {c is linkCell/fin}]}
set u [list a b]
t {une valeur sans type}                 {expr {u is linkCell/fin}}
