# t185 — le type réservé verb : un préfixe de commande (un rappel), vérifié à
# l'entrée : le verbe existe, il est qualifié dans l'espace de noms de celui
# qui l'écrit, son espèce (info cmdtype, lambda) est la variante
# (13 décembre, étape 1 ; la signature viendra ensuite).
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} {set r "ERREUR $r"}
    puts [format "%-36s %s" $label $r]
}
proc p {a b} {list $a $b}
namespace eval minuterie { proc tic {} {return tic} }
coroutine gen apply {{} {yield; yield 1}}
interp alias {} pp {} p

puts "-- l'espèce, la qualification"
t {native}                           {set {verb}f {lsearch -exact}; list $f [type get $f]}
t {proc}                             {set {verb}g {p 1}; list $g [type get $g] [{*}$g 2]}
t {alias}                            {set {verb}a pp; type get $a}
t {ensemble}                         {set {verb}e {string length}; type get $e}
t {coroutine}                        {set {verb}c gen; type get $c}
t {lambda : son espace de noms}      {set {verb}l {apply {{x} {expr {$x*2}}}}; list $l [type get $l] [{*}$l 4]}
t {lambda écrite dans ::ns}          {namespace eval ns { set {verb}::ll {apply {{x} {expr {$x*3}}}} }; list $::ll [{*}$::ll 2]}
t {un nom qualifié là où on l'écrit} {namespace eval minuterie { set {verb}::m tic }; list $::m [{*}$::m]}
t {type cast}                        {type get [type cast verb {string length}]}

puts "-- les refus"
t {introuvable}                      {set {verb}h {nexistepas 1}}
t {vide}                             {set {verb}z {}}
t {lambda mal formée}                {set {verb}z {apply {x}}}
t {une espèce restreinte}            {set {verb/coroutine}r {p 1}}
t {par étiquette}                    {set {verb}d {/coroutine}{p 1}}
t {la bonne espèce}                  {set {verb/coroutine}r gen; type get $r}

puts "-- défini plus loin"
t {un nom pleinement qualifié}       {namespace eval ::plus {}; set {verb}u ::plus::tard; type get $u}
t {défini ensuite, appelé}           {proc ::plus::tard {x} {return ok$x}; {*}$u 1}

puts "-- compléter"
t {call : un appel}                  {set {verb}f2 {lsearch -exact}; set cc [call {*}$f2 {a b} b]; list $cc [type get $cc] [eval $cc]}
t {lappend : reste un verbe}         {set w [type cast verb p]; lappend w 1; list $w [type get $w] [{*}$w 2]}
t {lset du verbe : relu}             {lset w 0 lsearch; list $w [type get $w]}

puts "-- un paramètre {verb}"
proc toutes {{int}ms; {verb}rappel} { list $ms $rappel [type get $rappel] }
t {qualifié chez l'appelant}         {namespace eval minuterie { toutes 1000 tic }}
t {un préfixe}                       {toutes 10 {p 1}}
t {introuvable}                      {toutes 10 rien}
