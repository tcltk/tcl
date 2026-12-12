# t107 : v16z. type call ?TYPE? : l'appel courant comme valeur (l'appel réifié).
proc t {label script} {
    if {[catch {uplevel #0 $script} r]} { puts "$label: ERREUR $r" } else { puts "$label: $r" }
}
type def pt {{double}x; {double}y}

puts "--- l'enregistrement de la signature"
proc f {{pt}p; {double}dx ?= 0; {flag}-v; {int}-n; {"ascii", "dictionary", {string}command}-mode ?= ascii} {
    set r [type call]
    list [type get $r] $r
}
t "défauts"                 {f {1 2}}
t "options données"         {f -v -n 3 -command foo {1 2} 5}
t "type proc : record"      {dict get [type proc f] record}
proc lire {} {
    proc g {{pt}p; {double}dx ?= 0} { type call }
    set r [g {3 4} 2]
    list $r(p.x) $r(dx) [type get $r(p)]
}
t "chemins"                 {lire}

puts "--- variadiques, liens, classique"
proc vv {{string}s; {int}args...; {string}e} { type call }
t "variadique"              {set r [vv a 1 2 3 z]; list [type get $r] $r(args)}
proc chacun {{{list}vars; {list}valeurs}args...; {string}corps} { type call }
t "variadique produit"      {set r [chacun a {1 2} b {3 4} puts]; type get $r}
proc lien {{var.int}k; {int}d ?= 1} { type call }
set kk 5
t "lien : la valeur"        {set r [lien kk]; list [type get $r] $r}
t "lien absent : sans k"    {set r [lien zz]; list [type get $r] $r}
proc classique {a {b 2} args} { type call }
t "procédure classique"     {set r [classique 1 3 4 5]; list [type get $r] $r(args)}
proc rien {} { type call }
t "sans argument"           {rien}
t "lambda"                  {apply {{{int}a; {int}b} {type get [type call]}} 1 2}

puts "--- vers un type nommé"
type def Rec {{pt}p; {double}dx; {string}note ?= "-"}
proc h {{pt}p; {double}dx ?= 0} { type call Rec }
t "Rec"                     {set r [h {3 4} 1]; list [type get $r] $r}
proc {Rec}h2 {{pt}p; {double}dx ?= 0; {string}note} { type call Rec }
t "Rec, note donnée"        {h2 {1 2} 3 ici}
type def Rec2 {{int}a; {int}zz}
proc w3 {{int}a} { type call Rec2 }
t "champ sans locale"       {w3 1}
proc w4 {{int}a} { type call int }
t "pas un produit"          {w4 1}
proc w5 {{int}a} { type call nimp }
t "type inconnu"            {w5 1}

puts "--- erreurs"
t "hors procédure"          {type call}
t "trop d'arguments"        {proc w6 {} {type call a b}; w6}

puts "--- une convolution : le journal des appels"
set journal {}
proc {Rec}deplacer {{pt}p; {double}dx; {string}-note ?= "?"} {
    set evt [type call Rec]
    lappend ::journal $evt
    return $evt
}
deplacer {0 0} 1
deplacer -note retour {1 0} -1
t "journal"                 {lmap e $journal {list $e(p) $e(dx) $e(note)}}
t "types"                   {lmap e $journal {type get $e}}
