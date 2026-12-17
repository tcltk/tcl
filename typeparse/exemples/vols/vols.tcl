# Un réseau de vols dont l'arène est un objet TclOO.
#
# Les aéroports, les avions et les vols sont des variables typées de l'espace
# de l'objet ; un vol désigne ses aéroports et son avion par des liens, et le
# vol suivant de la rotation de son avion par un lien (une liste de 0 ou 1
# lien : « pas de suivant » ou « ce vol-là »). On modifie le modèle par les
# liens (insérer un vol dans une rotation, annuler) ; on l'aplatit en dicts
# pour calculer (un itinéraire au plus tôt).
foreach t {flight airport aircraft} { catch {type forget $t} }
type def airport  { {string}code; {string}city }
type def aircraft { {string}reg; {int}seats }
type def flight   { {string}number; {var.airport}from; {var.airport}to;
                    {int}dep; {int}arr; {var.aircraft}plane;
                    {list.var.flight}next }

proc hm {m} { format %02d:%02d [expr {$m / 60}] [expr {$m % 60}] }
proc mn {hm} { scan $hm %d:%d h m; expr {$h * 60 + $m} }

oo::class create Network {
    variable seq airports planes first

    constructor {} { set seq 0; set airports {}; set planes {}; set first {} }

    method New {type value} {
        set n [self namespace]::v[incr seq]
        set "::$type"$n $value          ;# la tête substituée : le type vient d'un argument
        return {&}$n
    }
    method airport {code city} {
        set a [my New airport [list $code $city]]
        dict set airports $code $a
        return $a
    }
    method aircraft {reg seats} {
        set p [my New aircraft [list $reg $seats]]
        dict set planes $reg $p
        return $p
    }
    # flight NUM FROM TO DEP ARR REG : un vol (hors rotation)
    method flight {num from to dep arr reg} {
        my New flight [list $num [dict get $airports $from] \
            [dict get $airports $to] [mn $dep] [mn $arr] [dict get $planes $reg] {}]
    }

    # Check A B : B peut suivre A dans une rotation (même avion, escale, horaire)
    method Check {a b} {
        upvar 0 $a A $b B
        if {$A(plane) ne $B(plane)} {
            return -code error "$B(number): not the same aircraft as $A(number)"
        }
        if {$A(to.code) ne $B(from.code)} {
            return -code error "$B(number) leaves $B(from.code), $A(number) lands at $A(to.code)"
        }
        if {$B(dep) < $A(arr) + 30} {
            return -code error "$B(number) leaves [hm $B(dep)], less than 30 min after $A(number) lands"
        }
    }
    # rotate REG F1 F2 ... : la rotation d'un avion, dans l'ordre
    method rotate {reg args} {
        foreach a [lrange $args 0 end-1] b [lrange $args 1 end] {
            my Check $a $b
            upvar 0 $a A
            set A(next) [list $b]
        }
        dict set first $reg [lindex $args 0]
    }
    # insertAfter F G : G entre F et son suivant (temps constant)
    method insertAfter {f g} {
        upvar 0 $f F $g G
        my Check $f $g
        if {[llength $F(next)]} { my Check $g [lindex $F(next) 0] }
        set G(next) $F(next)
        set F(next) [list $g]
    }
    # cancel F : retire F de sa rotation ; l'arène le balaiera
    method cancel {f} {
        upvar 0 $f F
        set reg $F(plane.reg)
        set c [dict get $first $reg]
        if {$c eq $f} {
            dict set first $reg [lindex $F(next) 0]
            return
        }
        while 1 {
            upvar 0 $c C
            set n [lindex $C(next) 0]
            if {$n eq ""} { return -code error "$F(number) is not in the rotation of $reg" }
            if {$n eq $f} {
                if {[llength $F(next)]} { my Check $c [lindex $F(next) 0] }
                set C(next) $F(next)
                return
            }
            set c $n
        }
    }
    # rotation REG : les vols de l'avion, dans l'ordre
    method rotation {reg} {
        set r {}
        for {set c [dict get $first $reg]} {$c ne ""} {set c [lindex [set ${c}(next)] 0]} {
            upvar 0 $c C
            lappend r "$C(number) $C(from.code)-$C(to.code) [hm $C(dep)]-[hm $C(arr)]"
        }
        return $r
    }
    # sweep : les racines sont les aéroports, les avions et les débuts de rotation
    method sweep {} {
        type sweep [self namespace] [concat [dict values $airports] \
            [dict values $planes] [dict values $first]]
    }
    method size {} { llength [info vars [self namespace]::v*] }

    # Flatten : les vols atteints par les rotations, en dicts (pour calculer)
    method Flatten {} {
        set fl {}
        dict for {reg c} $first {
            for {} {$c ne ""} {set c [lindex [set ${c}(next)] 0]} {
                upvar 0 $c C
                lappend fl [dict create number $C(number) from $C(from.code) \
                    to $C(to.code) dep $C(dep) arr $C(arr)]
            }
        }
        return $fl
    }
    # itinerary FROM TO ?AFTER? : l'arrivée au plus tôt, correspondances de 45 min
    method itinerary {from to {after 00:00}} {
        set best [dict create $from [expr {[mn $after] - 45}]]
        set via {}
        set flights [lsort -command {apply {{a b} {
            expr {[dict get $a dep] - [dict get $b dep]}}}} [my Flatten]]
        foreach f $flights {          ;# dans l'ordre des départs : un passage suffit
            lassign [lmap k {number from to dep arr} {dict get $f $k}] num a b dep arr
            if {[dict exists $best $a] && $dep >= [dict get $best $a] + 45
                    && (![dict exists $best $b] || $arr < [dict get $best $b])} {
                dict set best $b $arr
                dict set via $b [list $num $a $b [hm $dep] [hm $arr]]
            }
        }
        if {![dict exists $via $to]} { return "no connection" }
        set path {}
        for {set c $to} {$c ne $from} {set c [lindex [dict get $via $c] 1]} {
            set path [linsert $path 0 [dict get $via $c]]
        }
        return $path
    }
}
