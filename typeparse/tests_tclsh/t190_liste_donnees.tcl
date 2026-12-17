# 17 décembre (TIP 1, étape 3) : une liste fait des données (EDIAS) ; un appel se construit par call (ECIAL). list, lappend, linsert, lreplace, lset refusent une marque d'appel (une signification enregistrée), sauf sur une cible qui est un appel (une valeur command, une tête de type) ; les types, étiquettes, notes et options locales restent des données.
proc t {nom script} { if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }; puts [format "%-14s %s" $nom $r] }
t list         {list lsearch {a b} {~}^b}
t list-type    {set l [list {int}5 {(u=kg)}3]; list $l [note get [lindex $l 1]]}
t list-adv     {list a {-nocase}b}
t list-label   {list a {/x}b}
t lappend      {set L {}; lappend L {~}x}
t lappend-call {set cb [call lsearch {a b}]; lappend cb {~}^b; eval $cb}
t linsert      {linsert {a b} end {~}x}
t linsert-call {set cb [call lsearch {a b}]; eval [linsert $cb end {~}^b]}
t linsert-type {set r [linsert {command}[list lsearch {a b}] end {~}^b]; eval $r}
t lreplace     {lreplace {a b} 0 0 {eq}x}
t lset         {set L {a b}; lset L 0 {~}x}
t call         {set c [call lsearch {a b} {~}^b]; list $c [eval $c]}
proc relais {{(~,eq)}args} { lsearch {*}$args }
t relais       {relais {abc bcd} {~}^b}
proc relais2 {{(~,eq)}args} { call lsearch {*}$args }
t relais-call  {set c [relais2 {abc bcd} {~}^b]; list $c [eval $c]}
proc relais3 {{(~,eq)}args} { list lsearch {*}$args }
t relais-list  {relais3 {abc bcd} {~}^b}
t tirets       {list {--}a}

# --- les formes compilées en ligne (le bytecode) : la même règle
proc r1 {{(~,eq)}args} { list lsearch {*}$args }
t list-expand {r1 {abc} {~}^b}
proc r2 {{(~,eq)}args} { set r {}; foreach a $args { lappend r [list $a] }; set r }
t list-var   {r2 {~}x}
proc r3 {{(~,eq)}args} { set r {}; foreach a $args { lappend r $a }; set r }
t lappend-var {r3 {~}x}
proc r4 {{(~,eq)}args} { linsert {a b} 0 {*}$args }
t linsert-exp {r4 {~}x}
proc r5 {{(~,eq)}args} { set c [call lsearch {abc bcd}]; set c [linsert $c end {*}$args]; eval $c }
t linsert-call {r5 {~}^b}
proc r6 {{(~,eq)}args} { lsearch {*}$args }
t relais      {r6 {abc bcd} {~}^b}
proc r8 {{(~)}args} { foreach a $args { set l [list x]; lset l 0 $a }; set l }
t lset-var    {r8 {~}x}
proc r9 {{(~)}args} { dict create k {*}$args }
t dict        {r9 {~}x}
