# t172 — le script structuré : une liste de commandes (7 décembre)
# Une somme étiquetée par commande ; le constructeur est une procédure typée
# dont les mots de args lisent leur étiquette, comme set {T}x a b c.
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }
    puts [format "%-36s %s" $label $r]
}
type def commande {{list}l, {string}s, {string}e}
type def script {list.commande}
proc {script}script {{script}args} { set args }

t "constructeur : variantes" {
    set s [script {/l}[list set a 1] {/e}{b = $a * 10} {/s}{puts $a}]
    list [type get $s] [lmap c $s {type variant $c}]
}
t "le mot annoté reste dans /l" {
    set s [script {/l}[list set {int}b 0]]
    lindex [tcl::unsupported::representation [lindex [lindex $s 0] 1]] 3
}
t "set {script}s : même chose" {
    set {script}s {/l}[list incr n] {/s}{puts $n}
    lmap c $s {type variant $c}
}
t "sans étiquette : ambigu" {
    script [list set a 1]
}
t "args en list.commande : variantes" {
    proc {list.commande}morceaux {{list.commande}args} { set args }
    lmap c [morceaux {/l}[list set a 1] {/s}x] {type variant $c}
}
t "list.commande vers script : cast" {
    set {list.commande}x {/l}a {/s}b
    set {script}y $x
}
