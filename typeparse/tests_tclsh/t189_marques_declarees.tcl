# 17 décembre (TIP 1, étape 2) : une procédure déclare les marques que régit chaque paramètre ({{T}(marques)}nom, {(marques)}nom) et les adverbes de son nom ({(-adv)}nom, {{T}(-adv)}nom) : la rection est posée à la définition, chaque mot vérifié contre son paramètre.
proc t {nom script} { if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }; puts [format "%-12s %s" $nom $r] }
proc trouve {L {(~,glob,eq,==)}motif} { set r {}; foreach e $L { if {[mark match motif $e]} { lappend r $e } }; set r }
t nontype    {trouve {abc bcd a*} {~}^a}
t nontype2   {trouve {abc bcd a*} {eq}a*}
t refus1     {trouve {~}{abc} x}
t refus2     {trouve {a} {<}f}
t info       {info args trouve}
proc {int}compte {{{list}()}L; {{string}(~,eq)}motif} { set n 0; foreach e $L { if {[mark match motif $e]} { incr n } }; set n }
t type       {compte {abc bcd} {~}^b}
t typerefus  {compte {abc} {==}1}
t typeint    {compte {abc} {int}5}
proc relais {{(<,<<,<@,>,>>,>@)}args} { set r {}; foreach a $args { lappend r [mark get a] }; set r }
t args       {relais {<}a {<<}b c {>@}d}
t argsrefus  {relais {~}x}
proc {(-vite,-lent)}allure {x} { list [mark] $x }
t adverbe    {{-vite}allure 1}
t adverbe2   {allure 2}
t advrefus   {{-rapide}allure 3}
proc {{int}(-double)}dbl {{int}x} { expr {[mark] eq "-double" ? 2*$x : $x} }
t advtype    {list [dbl 3] [{-double}dbl 3]}
t mauvais    {proc pm {{(~,}x} {}}
t sansmarque {proc ps {a b} {list $a $b}; ps 1 2}
t sansrefus  {ps {~}1 2}
t redefinir  {proc trouve {L motif} {return redef}; trouve {a} {~}a}
oo::class create C { method m {{(~)}x} { return $x } }
C create obj
t methode    {obj m {~}a}
