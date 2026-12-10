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
t "hors table"               {lsearch $L {%}x}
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
t "set m {~}^a"              {set m {~}^a; list $m [annot m]}
t "le pronom : lsearch \$m"  {set m {~}^a; lsearch -all $L $m}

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
t "eval d'une liste de mots" {set c [list lsearch -all $L {~}^a]; eval $c}
t "lindex : un pronom"       {set w [list x {~}^b]; lsearch -all $L [lindex $w 1]}
proc {script}script {{script}args} { set args }
t "script structuré /l"      {eval [script {/l}[list lsearch -all $L {~}^a]]}

puts "-- les options de type restent lues"
t "type def {-compact}"      {type def {-compact}oct list.int(u,8); type canonic [type cast oct {1 2}]}
t "set {-v}x : un nom"       {set {-v}x 1}
