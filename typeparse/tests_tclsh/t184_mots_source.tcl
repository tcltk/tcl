# t184 — les mots source : le type réservé words et la variante command/words.
# Chaque élément est le texte source d'un mot ($L, "x $y", {a b}, [f $x]),
# substitué à l'évaluation ; un argument ajouté par une commande de liste est
# un mot-valeur (protégé), {words}X le source X (13 décembre).
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} {set r "ERREUR $r"}
    puts [format "%-36s %s" $label $r]
}
set L {a b c}; set x 5

puts "-- une commande en mots"
t {{/words}}                         {set {command}c {/words}{puts "x vaut $x"}; list $c [type get $c]}
t {ses mots}                         {list [llength $c(words)] $c(words.1)}
t {évaluée : substitutions alors}    {set x 6; set r [eval $c]; set x 5; set r}
t {plusieurs commandes}              {set {command}z {/words}{a; b}}
t {le type words}                    {set w [type cast words {puts "a b" $x}]; list [type get $w] $w [llength $w] [lindex $w 1]}

puts "-- compléter"
t {lappend : un mot-valeur}          {set {command}d {/words}{list $x}; lappend d {a b}; list $d [eval $d]}
t {lappend {words} : un mot source}  {set {command}d {/words}{list}; lappend d {words}{$x} {words}{[llength $L]}; list $d [eval $d]}
t {un mot qui porte une tête}        {set {command}d {/words}{lsearch {a b}}; lappend d {~}^b; list $d [eval $d]}
t {linsert : la variante reste}      {set {command}d {/words}{lsearch b}; set r [linsert $d 1 $L]; list $r [type get $r] [eval $r]}
t {lset}                             {set {command}d {/words}{lsearch $L z}; lset d end c; list $d [eval $d]}
t {lreplace}                         {set {command}d {/words}{lindex $L 0}; set r [lreplace $d end end 2]; list $r [eval $r]}
t {une valeur à substituer, protégée} {set {command}d {/words}{list}; lappend d {$x} {[f]}; list $d [eval $d]}

puts "-- dans un script, dans expr"
t {script}                           {set {script}s [call set y 1] {/words}{puts "y=$y"}; set s}
t {script évalué}                    {eval $s}
t {le membre script d'un nœud cmd}   {set {expr}E {[llength $L] + 1}; list [type get $E(left.script)] $E(left.script) [expr $E]}
t {lui ajouter un argument}          {set {expr}E {[list $x] eq "5 5"}; lappend {E(<**>((.kind eq "cmd")).script)} {words}{$x}; list $E [expr $E]}
t {plusieurs commandes : une chaîne} {::tcl::expr::tree {"[a; b]" eq 1}}

puts "-- un appel /s se lit en mots"
set {command}s {/s}{puts "x vaut $x"}
t {llength, lindex}                  {list [llength $s] [lindex $s 1]}
t {linsert : command/words}          {set r [linsert $s 1 -nonewline]; list $r [type get $r]}
t {lappend sous contrat}             {set {command}c {/s}{lsearch $L}; lappend c b; list $c [type get $c] [eval $c]}
t {lset}                             {set {command}c {/s}{lsearch $L z}; lset c end c; list $c [eval $c]}
t {plusieurs commandes : refus}      {set {command}m {/s}{a; b}; lappend m x}
t {/e : refus}                       {set {command}e {/e}{$x + 1}; lappend e x}
t {foreach : les mots}               {set r {}; foreach w $s {lappend r $w}; set r}

puts "-- la chaîne d'un appel, d'un script"
set c [call lsearch {a b} {~}^b]
t {string range : les têtes}         {string range $c 0 end}
t {string length, first}             {list [string length $c] [string first ~ $c]}
set {script}sc [call set y 1] $c
t {un script}                        {list [string length $sc] [string range $sc end-4 end]}
t {/words}                           {set {command}w {/words}{puts "a $x"}; list [string length $w] [string range $w 5 end]}
