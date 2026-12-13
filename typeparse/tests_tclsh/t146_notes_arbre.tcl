# t146 (v18i) : les notes arborescentes. Rangées en feuilles (a.b=v),
# lues regroupées (te::EcrireNotes) ; note get CHEMIN lit une branche ou une
# valeur ; note dict rend un dict ; note merge écrit un héritage.
proc t {nom script} {
    if {[catch {uplevel 1 $script} r]} {set r "ERREUR $r"}
    puts [format "%-30s %s" $nom $r]
}
set v [note set {style.(gras,couleur=rouge),lien.cible="https://tcl.tk",taille=12} 5]

puts "== note get : regroupé"
t "tout"                         {note get $v}
t "une branche"                  {note get $v style}
t "une valeur"                   {note get $v style.couleur}
t "une feuille sans valeur"      {note get $v style.gras}
t "chemin absent"                {note get $v police}
t "chemin invalide"              {note get $v a=1}
t "trois niveaux"                {note get [note set {a.b.(c=1,d=2),a.e=3} 0]}
t "une branche profonde"         {note get [note set {a.b.c.d=1} 0] a.b}
t "notes à plat"                 {note get [note set {mm,hello} 0]}
t "une note qui n'est pas un mot" {note get [lindex [list {("int(u,8)")}5] 0]}
t "relu à l'identique"           {set c [note get $v]; expr {[note get [note set $c 0]] eq $c}}
t "UTF-8 cité"                   {note get [note set {"une clé"="é \"q\""} 0]}

puts "== note dict"
t "imbriqué"                     {note dict $v}
t "dict get"                     {dict get [note dict $v] style couleur}
t "-paths (sans ambiguïté)"      {note dict -paths $v}
t "sans notes"                   {note dict 5}

puts "== note merge : un héritage écrit"
set parent [note set {style.italique,police=serif,taille=10} x]
t "l'enfant l'emporte"           {note get [note merge $parent $v]}
t "la valeur reste l'enfant"     {note merge $parent $v}
t "type gardé"                   {type get [note merge $parent [note set a [type cast int 3]]]}

puts "== valeurs calculées entre accolades : =\$nom, =\[script\] (v18j)"
# 10 décembre (TIP 1 § 3.8) : une note s'écrit dans une section, {(k=$c)}5 ;
# une tête seule est adressée au verbe.
# Comme le texte d'expr, celui d'une annotation est littéral pour le
# parseur ; la machinerie des annotations substitue les valeurs de notes,
# quand le mot est évalué, dans la portée de celui qui l'a écrit. Une
# substitution est une valeur entière, jamais relue.
proc url {p} { return "https://tcl.tk/$p" }
set c rouge
t "variable"                     {note get [lindex [list {(style.couleur=$c)}5] 0]}
set c "bleu,gras"
t "une virgule reste une valeur" {note get [lindex [list {(style.couleur=$c)}5] 0] style.couleur}
t "commande"                     {note get [lindex [list {(lien.cible=[url a.b])}$c] 0]}
t "dans un groupe"               {note get [lindex [list {(style.(gras,couleur=$c))}5] 0]}
t "\${nom}"                       {set {d e} x; note get [lindex [list {(k=${d e})}5] 0]}
t "variable absente"             {list {(k=$nulle)}5}
t "script en erreur"             {list {(k=[error boum])}5}
t "portée de l'auteur"           {apply {{} {set c local; note get [lindex [list {(k=$c)}5] 0]}}}
t "vers un paramètre non typé"   {apply {{v} {note get $v k}} {(k=$c)}5}
t "{{T}(notes)}"                  {set y {{int}(unite=$c)}5; list [type get $y] [note get $y unite]}
t "un champ dépendant intact"    {type def P146 {{int}n; {list($n).int}v}; set {P146}p 2 {1 2}; set p(v)}
t "\$ cité : littéral"            {note get [note set {a="$c"} 1] a}
t "relayé sans resubstituer"     {set v [note set {a="$c"} 1]; note get [lindex [list [annotated $v]] 0] a}
t "évalué une seule fois"        {set ::n 0; proc inc {} {incr ::n}; list {(k=[inc])}5; set ::n}
t "compilé"                      {apply {{} {set c z; set x 7; list [note get [lindex [list {(k=$c)}5] 0]] [note get [lindex [list {(k=$c)}$x] 0]]}}}
t "a,b écrit : deux notes"       {note dict [lindex [list {(a,b)}5] 0]}
