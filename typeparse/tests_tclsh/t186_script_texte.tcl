# 14 décembre : un texte donné à {script} devient un script, commande par
# commande (chacune un command/words) ; une valeur expr évaluée comme un
# script est une expression ; un script s'évalue par son texte, compilé.
proc t {nom script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }
    puts [format "%-12s %s" $nom $r]
}

# --- un texte lu en script : ses commandes, les commentaires sautés
set {script}s1 {set a 1   ;# commentaire
    # une ligne de commentaire
    puts "a=$a"; incr a}
t llength   {llength $s1}
t types     {lmap c $s1 {type get $c}}
t mots      {lindex $s1 1}
t eval      {eval $s1}
t vide      {set {script}v {}; list [llength $v] [eval $v]}
t comment   {set {script}cm {# rien}; list [llength $cm] [eval $cm]}
t syntaxe   {set {script}bad {puts "a}}

# --- des structures de contrôle maison
proc repeter {{int}n; {script}corps} {
    for {set i 0} {$i < $n} {incr i} { uplevel 1 $corps }
}
proc tantque {{expr}c; {script}corps} {
    while {[uplevel 1 $c]} { uplevel 1 $corps }
}
t repeter   {set c 0; repeter 5 {incr c 2}; set c}
t tantque   {set k 0; tantque {$k < 3} {incr k}; set k}
proc local {} { set x 7; repeter 2 {lappend l [expr {$x * 2}]}; set l }
t cadre     {local}
t typeparam {repeter 1 {set r [info level]}; set r}

# --- une expression évaluée comme un script : sa valeur
set x 5
set {expr}e {$x * 2}
t eval-e    {eval $e}
t uplevel-e {uplevel #0 $e}
proc tq2 {{expr}c} { set x 100; list [uplevel 1 $c] [eval $c] }
t cadres-e  {tq2 {$x + 1}}
t erreur-e  {set {expr}z {1 / 0}; eval $z}

# --- les codes de retour suivent ceux d'un script ordinaire
proc h {{script}corps} {uplevel 1 $corps}
t erreur    {h {error boom}}
t retour    {proc rr {} { h {return 42}; return 0 }; rr}
t break     {set n 0; foreach i {1 2 3} { h {if {$i == 2} break}; incr n }; set n}

# --- un script bâti commande par commande garde ses commandes /l
set {script}s2 [call set z 1] {/words}{puts "z=$z"}
t mixte     {eval $s2}
t texte     {set {script}s3 {set w 3; expr {$w + 1}}; eval $s3}
