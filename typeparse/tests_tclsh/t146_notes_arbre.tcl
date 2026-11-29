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
t "une note qui n'est pas un mot" {note get [lindex [list {int(u,8)}5] 0]}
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
