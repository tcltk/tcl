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

puts "-- la signature attendue : verb(signature, retour)"
proc cmpLen {a b} {expr {[string length $a] - [string length $b]}}
proc {int}cmpT {{string}a; {string}b} {expr {[string length $a] - [string length $b]}}
proc {int}cmpI {{int}a; {int}b} {expr {$a - $b}}
proc {string}cmpS {{string}a; {string}b} {string compare $a $b}
proc trois {x a b} {list $x $a $b}
proc opt {a {b 0}} {list $a $b}
proc va {a args} {list $a $args}
type def comparateur {verb({{string}a; {string}b}, int)}
t {non typée : l'arité}              {set {comparateur}c cmpLen; type get $c}
t {typée : les types, le retour}     {set {comparateur}c cmpT; type get $c}
t {un paramètre int : refus}         {set {comparateur}c cmpI}
t {un retour string : refus}         {set {comparateur}c cmpS}
t {le préfixe remplit le premier}    {set {comparateur}c {trois X}; type get $c}
t {trop peu}                         {set {comparateur}c trois}
t {le préfixe déjà plein}            {set {comparateur}c {trois X Y Z}}
t {défaut : 1 ou 2}                  {list [type get [type cast {verb({x})} opt]] [type get [type cast {verb({x y})} opt]]}
t {défaut : pas 3}                   {type cast {verb({x y z})} opt}
t {args reçoit le reste}             {type get [type cast {verb({x y z})} va]}
t {signature variable sans args}     {type cast {verb({x args})} opt}
t {lambda}                           {type get [type cast {verb({x}, int)} {apply {{x} {expr {$x*2}}}}]}
t {lambda : l'arité}                 {type cast {verb({x y})} {apply {{x} {expr {$x*2}}}}}
interp alias {} cmp2 {} trois Q
interp alias {} cmp3 {} cmpLen Q
t {un alias suivi}                   {type get [type cast comparateur cmp2]}
t {un alias trop plein}              {type cast comparateur cmp3}
t {une commande C : à l'appel}       {type get [type cast comparateur {string compare}]}
t {sur plusieurs lignes}             {set {verb({
       {string}a;
       {string}b
     }, int)}m cmpT; string match *proc [type get $m]}
proc trier {{comparateur}cmp; {list}L} { lsort -command $cmp $L }
t {un paramètre : lsort l'appelle}   {trier cmpLen {ccc a bb}}
t {un paramètre refusé}              {trier cmpI {ccc a bb}}
type def mm {double}; type def m {double}
type convert m mm {{{m}x} {expr {$x*1000}}}
proc {int}f {{mm}d} {return 1}
t {une conversion déclarée}          {type get [type cast {verb({{m}x}, int)} f]}
t {sans conversion}                  {type cast {verb({{string}x}, int)} f}
t {complété : verb tout court}       {set w [type cast comparateur cmpT]; lappend w x; list $w [type get $w]}

puts "-- le contrat à l'appel"
proc mauvais {a b} {return abc}
t {sous contrat : set c comme $c}    {set {comparateur}c cmpLen; expr {[set c] eq $c ? $c : "différents"}}
t {prouvé à l'entrée : tel quel}     {set {comparateur}d cmpT; set d}
t {lsort l'appelle}                  {lsort -command $c {ccc a bb}}
t {un retour faux}                   {set {comparateur}m mauvais; lsort -command $m {ccc a bb}}
t {{*} l'appelle}                    {{*}$c ab c}
t {le nombre d'arguments}            {{*}$c ab}
type def entiers {verb({{int}x}, int)}
proc double {x} {expr {$x*2}}
t {un argument lu dans son type}     {set {entiers}e double; {*}$e 4}
t {un argument refusé}               {{*}$e abc}
t {une commande C}                   {set {comparateur}n {string compare}; {*}$n a b}
t {relu : pas deux fois}             {set {comparateur}c2 $c; expr {$c2 eq $c}}
t {after}                            {set ::rr {}; set {verb({x})}af {lappend ::rr}; after 0 [list {*}$af fait]; update; set ::rr}
t {trace}                            {set {verb({a b op})}tr {apply {{a b op} {set ::tt $op}}}; set ::v 0; trace add variable ::v write $tr; set ::v 1; set ::tt}

puts "-- la rection passe par le contrat"
set Lr {a b c}
set {verb({{list}l; {string}p})}fr lsearch
t {sous contrat : la tête passe}     {{*}$fr $Lr {~}^b}
t {la rection de la cible}           {{*}$fr $Lr {zz}^b}
t {call : vérifiée à la construction} {lindex [call {*}$fr $Lr {~}^b] end}
proc mp {l p} {list $l $p}
set {verb({{list}l; {string}p}, int)}hr mp
t {une cible sans rection}           {{*}$hr $Lr {~}^b}

puts "-- les facilités des signatures typées"
proc {int}cmpV2 {{string}a; {string}args... ?= {}; {string}b} {llength $args}
proc {int}cmpV1 {{string}a; {string}args...; {string}b} {llength $args}
t {variadique au milieu, 4 mots}     {type get [type cast {verb({{string}a; {string}b; {string}c; {string}d}, int)} cmpV2]}
t {variadique au milieu, 2 mots}     {type get [type cast {verb({{string}a; {string}b}, int)} cmpV2]}
t {au moins une répétition}          {type cast {verb({{string}a; {string}b}, int)} cmpV1}
t {variadique des deux côtés}        {type get [type cast {verb({{string}a; {string}x...; {string}b}, int)} cmpV1]}
proc {int}pts {{{double}x; {double}y}p...} {llength $p}
t {répétition d'un produit}          {type get [type cast {verb({{double}a; {double}b}, int)} pts]}
t {un mot de trop}                   {type cast {verb({{double}a; {double}b; {double}c}, int)} pts}
proc lien {{var.int}n} {incr n}
t {lien : la signature donne un nom} {type get [type cast {verb({{var.int}x})} lien]}
t {lien : une valeur}                {type cast {verb({{string}x})} lien}
t {lien : la variable d'un autre type} {type cast {verb({{var.string}x})} lien}
t {lien : signature non typée}       {type get [type cast {verb({x})} lien]}
proc nom {n} {return $n}
proc {int}ival {{int}n} {return $n}
t {un nom pour une cible non typée}  {type get [type cast {verb({{var.int}x})} nom]}
t {un nom pour un int}               {type cast {verb({{var.int}x})} ival}
proc {int}cmpO {{flag}-nocase; {string}a; {string}b} {expr {[string length $a] - [string length $b]}}
t {options : « -- » ajouté}          {set {verb}o cmpO; set o}
t {une valeur « -no » reste valeur}  {lsort -command $o {-no xx -nocase}}
t {après les options du préfixe}     {set {verb}o2 {cmpO -nocase}; list $o2 [lsort -command $o2 {-no xx -nocase}]}
t {un positionnel au préfixe}        {set {verb}o3 {cmpO abc}; set o3}
type def point {{double}x; {double}y}
proc {{*}point}v {{double}h} {list 0 $h}
t {retour déplié : vérifié à l'appel} {set {verb({{double}h}, point)}uv v; list $uv [type get [{*}$uv 5]]}
proc ex {a {b 0}} {list $a $b}
t {défaut dans la signature}         {type get [type cast {verb({{string}a; {string}b ?= x})} ex]}
t {défauts : trop de mots possibles} {type cast {verb({{string}a; {string}b ?= x; {string}c ?= y})} ex}
t {une option dans la signature}     {type cast {verb({{flag}-x; {string}a})} ex}

puts "-- les mots du préfixe, la sous-commande d'un ensemble"
proc {int}cmpDecale {{int}d; {string}a; {string}b} {expr {[string length $a] - [string length $b] + $d}}
t {un mot qui entre : rangé typé}    {set {comparateur}cd {cmpDecale 2}; list $cd [type get [lindex $cd 1]] [lsort -command $cd {ccc a bb}]}
t {un mot qui n'entre pas}           {set {comparateur}cd {cmpDecale abc}}
t {sans signature aussi}             {set {verb}cd {cmpDecale abc}}
interp alias {} cd2 {} cmpDecale abc
t {les mots d'un alias}              {set {verb}cd cd2}
t {lambda typée}                     {set {verb}ld {apply {{{int}x; {string}y} {list $x $y}} zz}}
t {sous-commande inconnue}           {set {verb}e {string lenght}}
t {sous-commande et préfixe unique}  {set {verb}e {string len}; type get $e}
namespace eval monens { namespace export *; namespace ensemble create; proc {int}carre {{int}x} {expr {$x*$x}} }
t {ensemble suivi jusqu'à la cible}  {set {verb({{int}x}, int)}me {monens carre}; list $me [{*}$me 3]}
t {sa sous-commande inconnue}        {set {verb}me {monens cube}}
t {le mot d'après la sous-commande}  {set {verb}me {monens carre abc}}

puts "-- compléter un verbe sous contrat"
set {comparateur}cc cmpLen
set fc $cc
lappend fc abc
t {complété : application partielle} {list $fc [type get $fc] [{*}$fc xy]}
t {le mot ajouté compte}             {{*}$fc x y}
t {ne va plus dans comparateur}      {set {comparateur}g $fc}
type def unaire {verb({{string}b}, int)}
t {va dans un verbe à un argument}   {set {unaire}u $fc; list $u [{*}$u xy]}
t {verb tout court : déroulé}        {set {verb}h $fc; set h}
