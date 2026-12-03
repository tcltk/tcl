# v18m : les sauts d'un type récursif, T(<0><2><1>v)
# <…> suit une arête récursive (un chemin du type vers lui-même, calculé une
# fois dans le profil du type : typeprofile → edges). Le contenu d'un saut se
# lit le long de l'arête : un nom désigne un de ses champs ou variantes
# (facultatif), chaque collection prend un indice, une tranche, un tuple ou
# une clé. <> : la seule arête sans collection ; <*> : les enfants ; <**> :
# le nœud et ses descendants, en préordre. Les sauts se résolvent en pas
# ordinaires d'après le type : lecture et écriture ; <*> et <**> se lisent.
type def arbre {{double}v; {list.arbre}fils}
type def bin {"nil" | {{double}v; {bin}g; {bin}d}noeud}
type def liste {"fin" | {{double}v; {liste}suite}m}
type def rose {{int}v; {dict.rose}enfants}
type def tri {{double}v; {list(3).tri}fils}
type def foret list.arbre

puts "== arêtes"
foreach t {arbre bin liste rose foret list.arbre} {
    set d [::tcl::unsupported::typeprofile $t]
    puts "  $t : recursive [dict get $d recursive] edges [expr {[dict exists $d edges] ? [dict get $d edges] : "-"}]"
}

set T [type cast arbre {1.0 {{2.0 {}} {3.0 {{4.0 {}} {5.0 {}}}} {6.0 {}}}}]
set B [type cast bin {1.0 {2.0 nil {3.0 nil nil}} {4.0 nil nil}}]
set L [type cast liste {1.0 {2.0 {3.0 fin}}}]
set R [type cast rose {1 {a {2 {}} b {3 {c {4 {}}}}}}]
set F [type cast foret {{1.0 {}} {2.0 {{3.0 {}}}}}]
proc e {s} {
    upvar T T B B L L R R F F
    if {[catch {uplevel 1 [list subst -nobackslashes $s]} m]} {
        puts "  $s → ERREUR $m"
    } else {
        puts "  $s → $m ([type get $m])"
    }
}
puts "== lecture"
foreach s {
    {$T(<1>v)} {$T(<1><0>v)} {$T(<fils.1><1>v)} {$T(<1>.v)} {$T(<1><*>v)}
    {$T(<(0,2)>v)} {$T(<0:1>v)} {$T(<end>v)} {$T(<*>v)} {$T(<**>v)}
    {$T(<1>)} {$T(<**>fils)}
    {$B(<g>v)} {$B(<g><d>v)} {$B(<noeud.g>v)} {$B(<*>v)} {$B(<**>v)}
    {$L(<>v)} {$L(<><>v)} {$L(<suite>v)} {$L(<**>v)}
    {$R(<a>v)} {$R(<b><c>v)} {$R(<*>v)} {$R(<**>v)}
    {$F(1<0>v)} {$F(*<**>v)}
    {$T((v,<1>v,<1><1>v))}
} {e $s}
set i 1
e {$T(<$i><0>v)}

puts "== erreurs"
foreach s {
    {$T(<>v)} {$T(<g>v)} {$T(<9>v)} {$B(<0>v)} {$B(<>v)} {$B(<noeud>v)}
    {$B(<g><g>v)} {$F(<0>v)} {$T(<1)} {$T(1>)} {$T(<<1>>v)}
} {e $s}

puts "== écriture"
set T2 $T; set T2(<1><0>v) 40.0; puts "  $T2"
set B2 $B; set B2(<g><d>v) 30.0; puts "  $B2"
set L2 $L; set L2(<><>v) 9.5; puts "  $L2"
puts "  [catch {set T2(<*>v) 1} m] $m"
puts "  [catch {set T2(<**>v) 1} m] $m"

puts "== profils de chemin"
foreach {i t} {{<1><0>v} arbre {<g><d>v} bin {<**>v} arbre {<*>v} bin {<(0,2)>v} arbre {<1><0>v} {}} {
    if {$t eq ""} {set d [::tcl::unsupported::pathprofile $i]} else {set d [::tcl::unsupported::pathprofile $i $t]}
    puts "  $i ($t) : shape [dict get $d shape]"
    foreach p [dict get $d paths] {
        puts "      [dict get $p path] : [dict get $p steps][expr {[dict exists $p read] ? " → [dict get $p type], [dict get $p read]" : ""}]"
    }
}

# --- confrontation : arbres tirés au hasard -----------------------------
# chaque saut contre le chemin ordinaire équivalent ; <**> contre une
# procédure récursive en préordre ; <*> contre la liste des enfants ;
# l'écriture par saut contre l'écriture par chemin ordinaire.
expr {srand(154)}
set cpt 0
proc arbreRand {d} {
    global cpt
    set v [expr {[incr cpt] * 1.0}]
    set n [expr {$d > 3 ? 0 : int(rand()*4)}]
    set fils {}
    for {set k 0} {$k < $n} {incr k} {lappend fils [arbreRand [expr {$d + 1}]]}
    list $v $fils
}
proc prefixe {t} {
    set r [list [lindex $t 0]]
    foreach f [lindex $t 1] {lappend r {*}[prefixe $f]}
    return $r
}
proc binRand {d} {
    global cpt
    if {$d > 4 || rand() < 0.25} {return nil}
    list [expr {[incr cpt] * 1.0}] [binRand [expr {$d+1}]] [binRand [expr {$d+1}]]
}
proc binPrefixe {t} {
    if {$t eq "nil"} {return {}}
    concat [list [lindex $t 0]] [binPrefixe [lindex $t 1]] [binPrefixe [lindex $t 2]]
}
set bad 0; set nb 0
proc ecart {m} {global bad; incr bad; if {$bad < 8} {puts "  ÉCART $m"}}
for {set q 0} {$q < 200} {incr q} {
    set brut [arbreRand 0]
    set A [type cast arbre $brut]
    if {$A(<**>v) ne [prefixe $brut]} {ecart "<**> $brut"}
    incr nb
    if {$A(<*>v) ne [lmap f [lindex $brut 1] {lindex $f 0}]} {ecart "<*> $brut"}
    incr nb
    # des chemins de sauts au hasard, le long de l'arbre
    for {set r 0} {$r < 6} {incr r} {
        set node $brut; set hops {}; set plain {}
        while {[llength [lindex $node 1]] > 0 && rand() < 0.7} {
            set k [expr {int(rand()*[llength [lindex $node 1]])}]
            append hops "<$k>"
            lappend plain fils $k
            set node [lindex $node 1 $k]
        }
        set p1 "${hops}v"
        set p2 [join [concat $plain v] .]
        # (une substitution dans un index reste un seul nom : le chemin est
        # écrit dans le texte, par eval)
        if {[eval "set A($p1)"] ne [eval "set A($p2)"]} {ecart "$p1 / $p2"}
        incr nb
        # écriture
        set A1 $A; set A2 $A
        eval "set A1($p1) 99.5"; eval "set A2($p2) 99.5"
        if {$A1 ne $A2} {ecart "écriture $p1"}
        incr nb
    }
    set bb [binRand 0]
    if {$bb ne "nil"} {
        set Bq [type cast bin $bb]
        if {$Bq(<**>v) ne [binPrefixe $bb]} {ecart "bin <**> $bb"}
        incr nb
    }
}
puts "== hasard : $nb comparaisons, $bad écarts"
