# v18k : type canonic / type parse à toute profondeur, et leurs modalités
# (-type -notes -value -deep). Aller-retour exact sur des valeurs tirées au
# hasard : types des éléments sous any, notes des éléments et des champs,
# variantes notées, chaînes qui ont la forme d'un préfixe.
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} {set r "ERREUR $r"}
    puts [format "%-34s %s" $label $r]
}
type def mm int
type def pt {{mm}x; {mm}y}
type def temp {{double}celsius, {double}fahrenheit}
set o [note set ok [type cast mm 5]]

puts "== écriture"
t "list.any typé et noté"   {set {list.any}A [type cast mm 3] x [type cast pt {1 2}] [note set z [type cast mm 4]]; type canonic $A}
t "list.mm, élément noté"   {set {list.mm}M $o 7; type canonic $M}
t "produit, champ noté"     {set {pt}P $o 7; type canonic $P}
t "variante notée"          {set {list.temp}T {/celsius}1 [note set q [type cast temp/fahrenheit 2]]; type canonic $T}
t "dict.any"                {set {dict.any}D a [type cast mm 3] b $o; type canonic $D}
t "chaîne en forme de préfixe" {set {list.string}S {{a}b} {x y}; type canonic $S}
t "liste de listes"         {set {list.list.mm}LL [list $o 2] [list 3]; type canonic $LL}
t "liste sans type, notée"  {type canonic [list [note set a 1] 2]}

puts "== modalités de type canonic"
t "-type -notes"            {type canonic -type -notes $o}
t "-type"                   {type canonic -type $o}
t "-notes"                  {type canonic -notes $o}
t "-value"                  {type canonic -value $A}
t "-type -value"            {type canonic -type -value $A}
t "-type -value -deep"      {type canonic -type -value -deep $A}
t "-notes -value -deep"     {type canonic -notes -value -deep $A}
t "option inconnue"         {type canonic -zz $A}

puts "== modalités de type parse"
set c [type canonic $A]
t "tout"                    {set r [type parse $c]; list [type get [lindex $r 0]] [note get [lindex $r 3]]}
t "-value"                  {type parse -value $c}
t "-type (sans notes)"      {type canonic [type parse -type $c]}
t "-notes (sans types)"     {set r [type parse -notes $c]; list [type get $r] [type get [lindex $r 0]] [note get [lindex $r 3]]}
t "type inconnu"            {type parse {{{inconnu}(a)}{{{(b)}1} 2}}}
t "type inconnu, -value"    {type parse -value {{{inconnu}(a)}5}}
t "type inconnu, -notes"    {set r [type parse -notes {{{inconnu}(a)}5}]; list $r [note get $r]}
t "rien n'est exécuté"      {proc boom {} {error BOOM}; note get [type parse {{(a=[boom],b=$tcl_version)}x}]}

puts "== -list : {type notes valeur}"
set on [note set {src=capteur,ok} [type cast mm 5]]
t "canonic -list"           {type canonic -list $on}
t "lassign, puis refaire"   {lassign [type canonic -list $on] ty no va; expr {[type canonic [note set $no [type cast $ty $va]]] eq [type canonic $on]}}
t "affectation par tuple"   {apply {{} {expr {(ty, no, va) = [type canonic -list $::on]}; list $ty $no $va}}}
t "-list d'une liste"       {type canonic -list $M}
t "-list -deep"             {type canonic -list -deep $M}
t "-list -type -value"      {type canonic -list -type -value $M}
t "-list valeur nue"        {type canonic -list x}
t "-list variante"          {type canonic -list [type cast temp/fahrenheit 3]}
t "parse -list"             {type parse -list [type canonic $on]}
t "parse -list, type inconnu" {type parse -list {{{inconnu}(a,b=1)}5}}
t "parse -list -deep"       {type parse -list -deep [type canonic $M]}
t "parse -list nue"         {type parse -list {{bare}x}}
t "parse -list, pas canonique" {type parse -list zz}

puts "== aller-retour au hasard"
expr {srand(764)}
proc tire {n} {expr {int(rand() * $n)}}
proc note? {v} {
    if {[tire 3] == 0} {return [note set n[tire 9]=v[tire 9] $v]}
    return $v
}
proc scal {} {
    switch [tire 5] {
	0 {return [note? [type cast mm [tire 100]]]}
	1 {return [note? [type cast temp/celsius [tire 50]]]}
	2 {return [note? [type cast pt [list [tire 9] [tire 9]]]]}
	3 {return [note? [lindex {a {b c} {{x}y} {} {{(q)}r}} [tire 5]]]}
	4 {return [note? [type cast double [tire 9]]]}
    }
}
set bad 0
for {set k 0} {$k < 300} {incr k} {
    switch [tire 5] {
	0 {set n [tire 5]; set l {}; for {set i 0} {$i < $n} {incr i} {lappend l [scal]}; set v [type cast list.any $l]}
	1 {set n [tire 5]; set l {}; for {set i 0} {$i < $n} {incr i} {lappend l [note? [type cast mm [tire 9]]]}; set v [type cast list.mm $l]}
	2 {set v [type cast pt [list [note? [type cast mm 1]] [note? [type cast mm 2]]]]}
	3 {set n [tire 4]; set l {}; for {set i 0} {$i < $n} {incr i} {lappend l [note? [type cast temp/[lindex {celsius fahrenheit} [tire 2]] [tire 9]]]}; set v [type cast list.temp $l]}
	4 {set n [tire 3]; set d {}; for {set i 0} {$i < $n} {incr i} {lappend d k$i [scal]}; set v [type cast dict.any $d]}
    }
    set v [note? $v]
    set c1 [type canonic $v]
    if {[catch {type canonic [type parse $c1]} c2] || $c1 ne $c2} {
	incr bad
	if {$bad <= 5} {puts "ÉCART $c1\n   -> $c2"}
    }
    if {[type parse -value $c1] ne $v} {
	incr bad
	if {$bad <= 5} {puts "ÉCART -value $c1 : [type parse -value $c1] ne $v"}
    }
}
puts "300 valeurs, $bad écarts"
