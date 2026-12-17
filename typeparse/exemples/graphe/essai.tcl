source [file join [file dirname [info script]] graphe.tcl]
proc t {l s} { if {[catch {uplevel 1 $s} r]} {set r "ERREUR $r"}; puts [format "%-36s %s" $l $r] }
set g [Graph new]
foreach x {a b c d x y} { set $x [$g node [string toupper $x]] }
$g edge $a $b; $g edge $b $c; $g edge $c $a      ;# un cycle a → b → c → a
$g edge $d $a                                    ;# d pointe vers le cycle
$g edge $x $y; $g edge $y $x                     ;# un cycle isolé
$g root $a
t {nœuds}                             {$g size}
t {voisins de a}                      {$g neighbours $a}
t {balayage : d, x, y inatteignables} {$g sweep}
t {nœuds restants}                    {$g size}
$g unedge $a $b
t {a ne voit plus b}                  {$g neighbours $a}
t {balayage : b et c (en cycle)}      {$g sweep}
t {nœuds restants}                    {$g size}
t {un lien vers un nœud balayé}       {$g data $b}
set ns [info object namespace $g]
$g destroy
t {destroy libère l'arène}            {namespace exists $ns}
