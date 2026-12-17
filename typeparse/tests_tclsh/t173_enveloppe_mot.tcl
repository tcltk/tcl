# t173 — la grammaire de l'appel (TIP 1 § 3.8, 10 décembre) : l'enveloppe de
# mot. Une préposition ({~}, {-v}) ou un adverbe (sur le premier mot) écrits
# par la syntaxe ; une substitution livre le contenu (le pronom), seule la
# syntaxe livre l'enveloppe ({*}, l'évaluation d'une liste) ; le verbe régit
# ses prépositions et adverbes, les autres sont refusées avant l'appel.
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }
    puts [format "%-36s %s" $label $r]
}
set L {apple a1 b22 a333 3.0 x}

puts "-- lsearch : la sorte de motif est une préposition"
t "{~}"                      {lsearch -all $L {~}{^a[0-9]+$}}
t "{~}^a"                    {lsearch -all $L {~}^a}
t "{eq}"                     {lsearch $L {eq}a1}
t "{==}"                     {lsearch {1 2.0 3 4} {==}3.0}
t "glob, sans préposition"   {lsearch -all $L a*}
t "deux sortes"              {lsearch -exact $L {~}x}
t "hors table"               {lsearch $L {zz}x}
t "{--} admis partout"       {lsearch $L {--}-x}

puts "-- la rection : refus avant l'appel"
t "file delete {~}"          {file delete {~}*.zz}
t "string length {-v}"       {string length {-v}abc}
t "proc sans rection"        {proc P0 {a} {set a}; P0 {~}x}

puts "-- l'adverbe"
t "{-nonewline}puts"         {{-nonewline}puts stdout "<>"; puts ""; set _ ok}
t "adverbe inconnu"          {{-x}puts a}
t "adverbe non régi"         {{-nonewline}lsearch $L a}

puts "-- ranger : la préposition tombe"
t "set m {~}^a : refusé"     {set m {~}^a}
t "le pronom : lsearch \$m"  {set m ^a; lsearch -all $L $m}

puts "-- les procédures : annot par le nom"
proc P args { set r {}; foreach e $args { lappend r [annot e]:$e }; set r }
annot admit P *
t "args, foreach"            {P {~}a b {-v}c}
proc Q {motif liste} {
    list [annot motif] [lsearch -all $liste $motif] \
	[lsearch -all $liste [::tcl::annotate [annot motif] $motif]]
}
annot admit Q {~ eq}
t "pronom puis relais"       {Q {~}^a $L}
t "hors rection de Q"        {Q {-v}x $L}
proc A {} { annot }
annot admit A * {-vite}
t "l'adverbe d'une procédure" {{-vite}A}
t "annot hors procédure"     {annot}

puts "-- la citation livre"
proc R args { lsearch -all {*}$args }
annot admit R *
t "{*}\$args"                {R $L {~}^a}
# 17 déc. (étape 3) : une liste fait des données ; un appel se construit par call
t "list refuse une marque"   {set c [list lsearch -all $L {~}^a]; eval $c}
t "eval d'un appel"          {set c [call lsearch -all $L {~}^a]; eval $c}
t "lindex : un pronom"       {set w [call x {~}^b]; lsearch -all $L [lindex $w 1]}
proc {script}script {{script}args} { set args }
t "script structuré /l"      {eval [script [call lsearch -all $L {~}^a]]}

puts "-- les options de type restent lues"
t "type def {-compact}"      {type def {-compact}oct list.int(u,8); type canonic [type cast oct {1 2}]}
t "set {-v}x : un nom"       {set {-v}x 1}

puts "-- toutes les têtes (10 décembre, modèle complet) : types et noms aussi"
t "set x {zz}5 : règle stricte"  {set v {zz}5}
t "set x {(zz)}5 : une note"     {set v {(zz)}5; set w $v; note get $w}
t "set x {int}5 : ambigu"        {set v {int}5}
t "{{int}()} : type explicite"     {set v {{int}()}5; type get $v}
proc U {a} {set a}
t "procédure non typée {int}"    {U {int}5}
proc {int}T {{int}a} {expr {$a + 1}}
t "procédure typée {int}"        {T {int}5}
t "lappend garde, lindex pronom" {set l {}; lappend l {int}5; type get [lindex $l 0]}
t {eval [list set {int}b 0]}     {eval [list set {int}b 0]; list $b [type get $b]}
t "script /l déclare"            {unset -nocomplain c; eval [script {/l}[list set {int}c 0] {/e}{c = 3 * 4}]; list $c [type get $c]}

puts "-- l'étiquette {/v} : une préposition comme les autres"
type def SS {{int}i, {string}s}
t "set {SS}v {/i}5"              {set {SS}v {/i}5; type variant $v}
t "set {SS}v {/s}\$x"            {set x 5; set {SS}v {/s}$x; type variant $v}
t "set x {/i}5 : sans type"      {set v {/i}5}
t "procédure non typée"          {U {/i}5}
proc {SS}V {{SS}a} {return $a}
t "procédure typée"              {type variant [V {/s}5]}
t "éléments d'une liste typée"   {set {list.SS}L {/i}1 {/s}a; lmap e $L {type variant $e}}
t "argument nommé"               {proc fa {{int}a; {int}b} {expr {$a - $b}}; fa {/b}1 {/a}10}
