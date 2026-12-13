# t178 — les têtes qualifiées (TIP 1 § 3.9) : {X(p)}mot, la forme d'une
# famille. Le noyau X est le texte avant la parenthèse ; les paramètres,
# entre parenthèses, sont lus par la commande comme une option. Une tête
# n'est jamais à la fois préposition et type : un texte de type ou une
# famille déclarée (elf(2), int(u,8)) reste un type.
# Puis exec : {<<(enc=X)}, {<<(binary)}, {>@(enc=X)}result, {>@(binary)}result
# (§ 4.3). La forme {{X}p}, une tête portée par la tête, est retirée.
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }
    puts [format "%-40s %s" $label [string map [list \n |] $r]]
}

puts "-- la forme d'une famille"
proc p {a} { list [annot a] [annot a {<< ~}] [annot a -params] }
annot admit p {<< ~}
t {{<<(enc=utf-8)}x}                    {p {<<(enc=utf-8)}x}
t {deux paramètres, un drapeau}         {p {<<(enc=utf-8, binary)}x}
t {forme retirée {{<<}enc=utf-8}}       {p {{<<}enc=utf-8}x}
t {un mot comme noyau}                   {proc pe {a} {list [annot a {eq}] [annot a -params]}; annot admit pe eq; pe {eq(nocase)}x}
t {sans paramètre}                      {p {<<}x}
t {sans tête}                           {p x}
t {forme substituée}                    {set e latin1; p "<<(enc=$e)"x}
t {compilé}                             {proc q {} {p {~(x=1)}y}; q}
t {la rection lit le noyau}             {p {%(a=1)}x}
t {paramètres mal écrits}               {p {<<(=x)}x}

puts "-- un paramètre que la commande ne lit pas : une erreur"
t {lsearch {~(nocase)}}                 {lsearch {apple a1} {~(nocase)}^a}
t {{-nonewline(x=1)}puts}               {{-nonewline(x=1)}puts a}
t {{&(x)}exec}                          {{&(x)}exec echo}

puts "-- les formes voisines, inchangées"
t {somme anonyme}                       {set {{int}i, {string}s}s1 {/i}5; type get $s1}
t {note {(u=kg)}}                       {set n1 {(u=kg)}5; note get $n1 u}
t {dépliage {{*}T}}                     {proc {{*}list.int}mk {} {list 1 2}; mk}
t {une famille de types}                {set {int(u,8)}octet 5; type get $octet}
t {un type préfixe}                     {set {list(3).int}L3 1 2 3; type get $L3}
type def {elf({int}n)} {list($n).int}
t {une famille déclarée}                {set {elf(2)}e2 1 2; type get $e2}
t {une famille mal écrite}              {set {elf(zz)}e3 1 2}
t {un texte de type passé à exec}       {exec echo {int(u,8)}x}

puts "-- exec : l'encodage de << et du résultat"
close [file tempfile tmp]
set dir [file join [file dirname $tmp] t178_[pid]]
file delete $tmp
file mkdir $dir
set cat [file join $dir cat.tcl]
set f [open $cat w]
puts $f {fconfigure stdin -translation binary; fconfigure stdout -translation binary
puts -nonewline [read stdin]}
close $f
set sh [info nameofexecutable]
proc hex {s} { binary encode hex $s }
t {binaire aller-retour}                {set b [binary decode hex 000d0a0dff800a]; expr {[exec $sh $cat {<<(binary)}$b {>@(binary)}result] eq $b}}
t {{<<(enc=utf-16le)}}                  {hex [exec $sh $cat {<<(enc=utf-16le)}aé {>@(binary)}result]}
t {{<<(enc=iso8859-1)}}                 {hex [exec $sh $cat {<<(enc=iso8859-1)}é {>@(binary)}result]}
t {{>@(enc=iso8859-1)}result}           {exec $sh $cat {<<(binary)}\xe9 {>@(enc=iso8859-1)}result}
t {binary garde le saut de ligne}       {string length [exec $sh $cat {<<(binary)}a\n {>@(binary)}result]}
t {binary : octets seulement}           {exec $sh $cat {<<(binary)}€}
t {enc : caractère inencodable}         {exec $sh $cat {<<(enc=iso8859-1)}€}
t {encodage inconnu}                    {exec $sh $cat {<<(enc=zork)}x}
t {paramètre inconnu}                   {exec $sh $cat {<<(zz=1)}x}
t {binary et enc}                       {exec $sh $cat {<<(binary,enc=utf-8)}x}
t {{>} n'en prend pas}                  {exec $sh $cat {<<}x {>(enc=utf-8)}[file join $dir f]}
t {-encoding et paramètres}             {exec -encoding utf-8 $sh $cat {>@(enc=utf-8)}result}
t {forme substituée}                    {set e utf-16le; hex [exec $sh $cat "<<(enc=$e)"a {>@(binary)}result]}
catch {file delete -force $dir}
