# t172 — le script structuré : une liste de commandes (7 décembre)
# Types intégrés : command = {{list}l, {string}s, {string}e}, script = list.command.
# Une valeur script s'évalue commande par commande, sans repasser par sa chaîne ;
# sa chaîne est le texte des commandes, une par ligne.
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }
    puts [format "%-36s %s" $label $r]
}
proc {script}script {{script}args} { set args }

t "constructeur : variantes" {
    set s [script {/l}[list set a 1] {/e}{b = $a * 10} {/s}{puts $a}]
    list [type get $s] [lmap c $s {type variant $c}]
}
t "set {script}s : même chose" {
    set {script}s {/l}[list incr n] {/s}{puts $n}
    lmap c $s {type variant $c}
}
t "sans étiquette : ambigu" {
    script [list set a 1]
}
t "args en list.command" {
    proc {list.command}morceaux {{list.command}args} { set args }
    lmap c [morceaux {/l}[list set a 1] {/s}x] {type variant $c}
}
t "list.command vers script : cast" {
    set {list.command}x {/l}a {/s}b
    set {script}y $x
}
t "évaluation" {
    set a 3
    eval [script {/s}{set {int}b 0} {/e}{b = $a * 10} {/l}[list incr b]]
    list $b [type get $b]
}
t "texte du script" {
    set a 3
    set s [script {/s}{set {int}b 0} {/e}{b = $a * 10} {/l}[list puts "x y \{z"]]
    string cat $s
}
t "texte relu" {
    set a 3
    unset -nocomplain b
    set s [script {/s}{set {int}b 0} {/e}{b = $a * 10} {/l}[list incr b]]
    eval [string range "x$s" 1 end]
    list $b [type get $b]
}
t "les objets passent intacts" {
    set d [dict create k 1]
    proc garde {v} { tcl::unsupported::representation $v }
    lindex [eval [script {/l}[list garde $d]]] 3
}
t "dans une procédure" {
    proc f {} { set a 7; eval [script {/e}{c = $a + 1} {/s}{set d $c}]; list $c $d }
    f
}
t "uplevel #0" {
    proc k {} { uplevel #0 [script {/s}{set yy 6}] }
    k
    set ::yy
}
t "after" {
    set ::g 0
    after 1 [script {/l}[list incr ::g] {/s}{set ::fini 1}]
    vwait ::fini
    set ::g
}
t "erreur et errorInfo" {
    catch {eval [script {/l}[list set xx 1] {/s}{error boum}]} m o
    list $m [lindex [split [dict get $o -errorinfo] \n] 3]
}
t "break traverse" {
    set r {}
    foreach i {1 2 3} { eval [script {/s}{if {$i==2} break}]; lappend r $i }
    set r
}
t "script vide" {
    eval [script]
}
t "type script réservé" {
    type def script {list}
}
