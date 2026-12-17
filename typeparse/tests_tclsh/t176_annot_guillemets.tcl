# t176 — l'annotation substituée "…"mot (TIP 1 § 3.7) : la tête d'un mot
# écrite entre guillemets est substituée, comme une chaîne entre guillemets ;
# elle est connue à l'exécution seulement. {X}mot reste la forme littérale.
# Le relais : une procédure transmet la préposition qu'elle a reçue.
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }
    puts [format "%-40s %s" $label $r]
}
set L {apple a1 b22 a333 3.0 x}
set k ~

puts "-- la tête substituée"
t {lsearch "$k"^a}                     {lsearch -all $L "$k"^a}
t {lsearch "[string index ~x 0]"^a}    {lsearch -all $L "[string index ~x 0]"^a}
t {lsearch "eq"a1 (littérale)}         {lsearch $L "eq"a1}
t {même résultat que {~}^a}            {expr {[lsearch -all $L "$k"^a] eq [lsearch -all $L {~}^a]}}
t {la tête est vérifiée (rection)}     {set j zz; lsearch $L "$j"x}
t {erreur dans la tête}                {lsearch $L "[error boum]"x}

puts "-- le relais d'une préposition"
proc cherche {motif liste} {
    switch -- [annot motif {~ eq}] {
        ~  { lsearch -all -regexp $liste $motif }
        eq { lsearch -all -exact $liste $motif }
        default { lsearch -all $liste $motif }
    }
}
annot admit cherche {~ eq}
proc trouve {motif liste} { cherche "[annot motif]"$motif $liste }
annot admit trouve {~ eq}
t {trouve {~}^a}                       {trouve {~}^a $L}
t {trouve {eq}a1}                      {trouve {eq}a1 $L}
t {trouve a* (sans tête)}              {trouve a* $L}

puts "-- compilé dans une procédure"
proc p {k m} { lsearch -all {apple a1 b22 a1} "$k"$m }
t {p ~ ^a}                             {p ~ ^a}
t {p eq a1}                            {p eq a1}

puts "-- le type et les notes substitués"
set unite int; set x 5; set c rouge
t {set {int}y "$unite"$x}              {set {int}y "$unite"$x; type get $y}
t {set y "{$unite}()"$x}               {set y "{$unite}()"$x; type get $y}
t {set v "(couleur=$c)"$x}            {set v "(couleur=$c)"$x; list $v [note get $v couleur]}
t {note substituée, compilée}          {proc pn {u x} {set v "(u=$u)"$x; note get $v u}; pn kg 3}

puts "-- les mots restent des mots"
t {"" n'est pas une tête}              {string length ""x}
t {"q"= reste une erreur}              {string length "q"=x}
t {pas de double tête}                 {lsearch $L {~}"eq"x}
t {subst ne voit pas de tête}          {subst {"a"b}}
t {info complete}                      {info complete {lsearch $L "$k"x}}
