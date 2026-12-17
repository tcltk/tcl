# t199 — type sweep ARÈNE RACINES (17 décembre) : les variables typées de
# l'arène que les racines n'atteignent plus par des liens sont supprimées,
# cycles compris ; un graphe dont l'arène est un objet TclOO
# (exemples/graphe/graphe.tcl).
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }
    puts [format "%-40s %s" $label $r]
}
set here [file dirname [info script]]
source [file join $here .. exemples graphe graphe.tcl]

puts "-- le graphe (arène : un objet)"
Graph create g199
set ns [info object namespace g199]
foreach x {a b c d x y} { set $x [g199 node [string toupper $x]] }
g199 edge $a $b; g199 edge $b $c; g199 edge $c $a
g199 edge $d $a
g199 edge $x $y; g199 edge $y $x
g199 root $a
t {six nœuds}                            {g199 size}
t {voisins de a}                         {g199 neighbours $a}
t {balayage : d, x et y}                 {g199 sweep}
t {restent a, b, c}                      {lsort [lmap v [info vars ${ns}::n*] {set ${v}(data)}]}
g199 unedge $a $b
t {balayage : le cycle b, c}             {g199 sweep}
t {un lien vers un nœud balayé : erreur}  {catch {g199 data $b}}
t {rien à balayer}                       {g199 sweep}
g199 destroy
t {destroy libère l'arène}               {namespace exists $ns}

puts "-- type sweep seul"
namespace eval ::A199 { variable compteur 7 }
catch {type forget n199}
type def n199 { {int}v; {list.var.n199}out }
set {n199}::A199::p [list 1 {}]
set {n199}::A199::q [list 2 [list ::A199::p]]
set {n199}::A199::r [list 3 {}]
set {n199}::hors [list 4 [list ::A199::r]]
t {racine par son nom, relatif}          {type sweep ::A199 q}
t {q, p restent ; le compteur aussi}     {lsort [info vars ::A199::*]}
t {un lien hors de l'arène : pas suivi}  {info exists ::hors}
t {racine par un lien}                   {type sweep ::A199 [list {&}::A199::p]}
t {l'espace global est refusé}           {type sweep :: {}}
t {un espace inconnu}                    {type sweep ::nulle199 {}}
