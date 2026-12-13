# t183 — le type réservé expr : une expression rangée en arbre étiqueté
# (n, pre, call, tuple, seq, var, word, lit, str, cmd, sub), que les chemins,
# les sauts <…> et les prédicats ((…)) parcourent ; sa chaîne est son texte
# source (13 décembre).
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} {set r "ERREUR $r"}
    puts [format "%-36s %s" $label $r]
}

puts "-- l'arbre"
foreach e {
    {a = 4; b = 5; $a*$b}
    {max($a, 2*$b) + 1}
    {(a,b) = $P}
    {[llength $L] + [( $a + 1 )]}
    {"x$a" eq {y z}}
    {-$x ** 2}
    {$x ? 1 : 2}
    {$a - ($b - $c)}
    {(2 ** 3) ** 2}
    {"a\nb" ne $s}
} {
    t $e {list [::tcl::expr::tree $e] [::tcl::expr::source [::tcl::expr::tree $e]]}
}
t {source relue : même arbre} {
    set ok 1
    foreach e {{a = 4; b = 5; $a*$b} {max($a, 2*$b) + 1} {$x ? 1 : 2}
	{(2 ** 3) ** 2} {$a - ($b - $c)} {-$x ** 2}} {
	set t [::tcl::expr::tree $e]
	if {[::tcl::expr::tree [::tcl::expr::source $t]] ne $t} {set ok 0}
    }
    set ok
}
t {pas une expression}               {::tcl::expr::tree {1 +}}

puts "-- une valeur expr"
t {set {expr}}                       {set {expr}E {a = 4; b = 5; $a*$b}; type get $E}
t {sa chaîne : le source}            {set E}
t {expr l'évalue}                    {expr $E}
t {une variante}                     {type get $E(items.0)}
t {un champ}                         {set E(items.0.right)}
t {un membre de feuille}             {set E(items.2.left.name)}
t {items : liste d'expressions}      {list [type get $E(items)] $E(items)}
t {type cast}                        {type get [type cast expr {$x + 1}]}
t {refus}                            {set {expr}F {1 +}}
t {le profil : les arêtes}           {dict get [::tcl::unsupported::typeprofile expr] edges}

puts "-- les sauts"
set {expr}F {$a*$b + 1}
t {<left>}                           {set F(<left>)}
t {<left><right>}                    {set F(<left><right>)}
t {<right> (n ou pre, à la lecture)}  {set F(<right>)}
t {<left><right>name}                {set F(<left><right>name)}
t {<items.2> (tuple ou seq)}         {set E(<items.2>)}
t {<**>kind}                         {set E(<**>kind)}
t {écrire par un saut}               {set F(<left><right>name) c; set F}

puts "-- les prédicats"
set {expr}E {a = 4; b = 5; $a*$b + max($a, 2)}
t {.op}                              {list $E(<**>((.op eq "=")))}
t {.op et .left, puis .right}        {list $E(<**>((.op eq "=" && .left eq "a")).right)}
t {.kind}                            {list $E(<**>((.kind eq "var")).name)}
t {membre absent : non retenu}       {list $E(<**>((.name ne "")))}
t {.fn, .args}                       {list $E(<**>((.fn eq "max")).args)}
t {un chemin de membres}             {list $E(<**>((.left.op eq "*")).right)}
t {$ : le nœud}                      {list $E(<**>(($ eq "2")).kind)}
set v b
t {une substitution}                 {list $E(<**>((.left eq "$v")).right)}
t {<*> : les enfants}                {list $E(<*>((.kind eq "n")))}
t {erreur du prédicat}               {list $E(<**>((.op eq)))}
t {mal écrit, membres absents}      {list $E(<**>((.zz eq)))}
t {mal écrit, en écriture}          {set {E(<**>((.zz eq)))} 1}

puts "-- écrire à travers un prédicat"
t {un champ des retenus}             {set {E(<**>((.op eq "=" && .left eq "a")).right)} {100*$y}; set E}
t {les nœuds retenus}                {set {E(<**>((.name eq "a")))} {expr}{$q - 1}; set E}
t {lappend aux arguments}            {lappend {E(<**>((.fn eq "max")).args)} {$z}; set E}
t {chaque littéral}                  {set {E(<**>((.kind eq "lit")).text)} 9; set E}
t {<*> : un niveau}                  {set {E(<*>((.op eq "=")).right)} 0; set E}
t {aucun retenu}                     {set {E(<**>((.op eq "nope")).right)} 0; set E}
t {évaluée}                          {set y 2; set q 3; set z 1; expr $E}
t {la racine retenue}                {set {expr}G {1 + 2}; set {G(<**>((.op eq "+")))} 3}

puts "-- dans une procédure"
proc f {} {
    set {expr}E {a = 1; b = $a * 2}
    set {E(<**>((.left eq "b")).right)} {$a * 10}
    list $E [expr $E] $E(<**>((.kind eq "var")).name)
}
t {compilé}                          {f}

puts "-- le type constant {\"n\"}"
t {un champ constant}                {type def kc {{{"a"}k; {int}x}a | {{"b"}k; {string}y}b}; type def kc}
t {la variante se lit}               {list [type get [type cast kc {a 5}]] [type get [type cast kc {b hi}]]}
t {une autre valeur}                 {type cast kc {c hi}}
t {omis : sa seule valeur}           {set {kc/a}v {/x}5; set v}
t {expr : la définition}             {type def expr}
t {expr/n par ses champs}            {set {expr/n}x {/left}{$a} {/op}+ {/right}1; list $x [type get $x]}
t {kind ne change pas}               {set {expr}E {a = 4}; set E(right.kind) var}

puts "-- command/e : une valeur expr"
set a 4
t {set {command} {/e}}               {set {command}c {/e}{$a * 2}; list $c [type get $c] [eval $c]}
t {l'arbre}                          {::tcl::expr::tree $c}
t {un chemin dans l'arbre}           {set c(e.left.name)}
t {écrire dans l'arbre}              {set c(e.right) {$a + 1}; list $c [eval $c]}
t {dans un script}                   {set {script}s [call set y 1] {/e}{$y + $a}; list $s [eval $s]}
t {une expression fausse}            {set {command}z {/e}{1 +}}
t {un texte nu : l ou s}             {set {command}z {x + 1}}
