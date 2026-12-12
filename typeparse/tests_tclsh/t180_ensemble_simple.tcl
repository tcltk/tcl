# t180 — un nom simple et ses noms composés sous le même mot (TIP 1, note
# § 6 bis point 4). Un ensemble peut avoir une forme simple (-simple) :
# elle est appelée sans argument, ou quand le premier porte {--} (« une
# donnée, pas une sous-commande »). La donnée ne choisit jamais : un mot sans
# marque reste un nom de sous-commande. Démonstration : dict {--}k v.
proc t {label script} {
    if {[catch {uplevel 1 $script} r]} { set r "ERREUR $r" }
    puts [format "%-40s %s" $label $r]
}

puts "-- dict : la forme simple est dict create"
t {dict {--}a 1 b 2}                     {dict {--}a 1 b 2}
t {dict seul : un dict vide}             {list [dict]}
t {une clé nommée comme une sous-cmde}   {dict {--}get 1 keys 2}
t {sans marque : la sous-commande}       {dict get {a 1} a}
t {une donnée substituée reste donnée}   {set k get; dict {--}$k 1}
t {compilé dans une procédure}           {proc pd {v} {dict {--}x $v y 2}; pd 7}
t {nombre impair}                        {dict {--}a}
t {la configuration}                     {namespace ensemble configure dict -simple}

puts "-- un ensemble à soi"
namespace eval ::lg {
    namespace export level
    proc level {n} { return "niveau $n" }
    proc msg {args} { return "message : [join $args]" }
    namespace ensemble create -command ::log -simple ::lg::msg
}
t {log {--}level x}                      {log {--}level x}
t {log level 3}                          {log level 3}
t {log seul}                             {log}
namespace eval ::sans {
    namespace export a
    proc a {} { return A }
    namespace ensemble create -command ::sansforme
}
t {{--} sans forme simple}               {sansforme {--}a}
t {sans marque}                          {sansforme a}
