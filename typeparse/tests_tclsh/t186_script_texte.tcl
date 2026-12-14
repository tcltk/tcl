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

# --- la source gardée : le texte d'origine (lignes, commentaires, position)
proc b1 {{script}corps} { uplevel 1 $corps }
t chaine    {set {script}s4 {set a 1 ;# note
    set b 2}; set s4}
t ligne     {catch {b1 {set a 1; set b 2
    error boom}} m o; lindex [split [dict get $o -errorinfo] \n] 3}
b1 {
    set f [info frame 0]
    puts [format "%-12s %s %s %s" position [dict get $f type] \
	    [dict get $f line] [file tail [dict get $f file]]]
}
t yield     {coroutine co1 apply {{} { b1 { yield 1 }; return 2 }}; co1}
proc a1 {{expr}c} { uplevel 1 $c }
t yield-e   {coroutine co2 apply {{} { a1 {[yield 1] + 1} }}; co2 5}
# --- une écriture refait la source ; une copie ne touche pas l'original
t ecrit     {set {script}s5 {set w 1}; eval $s5; lappend s5 {/words}{incr w}
             list [eval $s5] [llength $s5]}
t copie     {set {script}s6 {set w 10}; set {script}s7 $s6; eval $s6
             lappend s7 {/words}{incr w}; list [eval $s6] [eval $s7]}
t expr-ch   {set {expr}e2 {$x*2}; list $e2 [eval $e2] [type get $e2]}
# --- deux appels, le même texte : la même réponse que le Tcl habituel
proc ligne {} {
    set r {}
    lappend r [b1 {dict get [info frame 0] line}]
    lappend r [b1 {dict get [info frame 0] line}]
}
t deux-sites {ligne}
t texte-lu  {set {script}s8 {set a 1; incr a}; list [string range $s8 0 6] [string length $s8]}
t expr-lu   {set {expr}e3 {$x+1}; list [expr $e3] [string range $e3 1 1]}

# --- un script /l (commande par commande) sans pile C : yield, profondeur
set {script}m3 [call set zz 1] {/words}{incr zz} [call incr zz 10]
t mixte-l   {eval $m3; set zz}
t yield-l   {list [coroutine co3 apply {{} {
    set {script}y [call set q 1] [call yield 7] {/words}{incr q}
    eval $y; set q }}] [co3]}
t erreur-l  {set {script}er [call set z 1] [call error boom]; catch {eval $er} m o
             lindex [split [dict get $o -errorinfo] \n] 3}
t break-l   {set n 0; foreach i {1 2 3} { set {script}br [call incr n] [call break]; eval $br }; set n}
proc g {} { set {script}gl [call set gv 5] {/words}{incr gv}; uplevel #0 $gl; namespace eval :: $gl; set ::gv }
t global-l  {g}
t global-e  {set {script}ge [call set ::gx 2] {/e}{$::gx * 3}; namespace eval :: $ge}
interp recursionlimit {} 200000
proc rec1 {k} { if {$k == 0} { return 0 }; set {script}s [call rec1 [expr {$k-1}]]; eval $s }
t profond   {rec1 20000}
interp recursionlimit {} 1000
