/*
 * tclTypeBinary.c --
 *
 *	Les représentations binaires des types : bitarray (popcount,
 *	bitlen), tailles et dispositions, « type binary encode / decode » et
 *	leur codec C, « type c export » (en-tête C), abi (caractéristiques
 *	de la machine). TIP « Représentations ».
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#include "tclTypesInt.h"
#include "tclCompile.h"
#include "tclTomMath.h"
#include <ctype.h>
#include <stddef.h>
#include <math.h>
#include "tclTypesLocal.h"

/* --------------------------------------------------------------------
 * bitarray(n, ordre) : lecture et écriture de bits dans un entier
 * (positions comptées depuis le poids faible, 0 = bit de droite).
 * -------------------------------------------------------------------- */

/* Les opérations mp_* échouent seulement faute de mémoire. */
#define MPOK(call) \
    do { \
	if ((call) != MP_OKAY) { \
	    Tcl_Panic("out of memory in bitarray operation"); \
	} \
    } while (0)

/* (value >> lo) mod 2^len, entier non négatif. */
int
TclBitsGet(
    Tcl_Interp *interp,
    Tcl_Obj *value,
    Tcl_Size lo,
    Tcl_Size len,
    Tcl_Obj **resultPtr)
{
    mp_int big, q, r;
    void *cd;
    int nt;
    Tcl_Obj *content = TCL_ANNOT_CONTENT(value);

    /*
     * 23/11 : sans copie, quand on lit au plus 64 bits d'un entier >= 0 :
     * la représentation est lue sur place (Tcl_GetNumberFromObj ne copie
     * pas les chiffres). Avant : une copie du grand entier par lecture,
     * O(n) pour un bit.
     */
    if (len <= 64 && lo >= 0
	    && Tcl_GetNumberFromObj(NULL, content, &cd, &nt) == TCL_OK) {
	if (nt == TCL_NUMBER_INT) {
	    Tcl_WideInt w = *(Tcl_WideInt *) cd;

	    if (w >= 0) {
		Tcl_WideUInt u = (lo >= 64) ? 0 : ((Tcl_WideUInt) w >> lo);

		if (len < 64) {
		    u &= (((Tcl_WideUInt) 1 << len) - 1);
		}
		*resultPtr = (u > (Tcl_WideUInt) WIDE_MAX)
			? NULL : Tcl_NewWideIntObj((Tcl_WideInt) u);
		if (*resultPtr != NULL) {
		    return TCL_OK;
		}
	    }
	} else if (nt == TCL_NUMBER_BIG && !mp_isneg((mp_int *) cd)) {
	    const mp_int *bp = (const mp_int *) cd;
	    Tcl_WideUInt u = 0;
	    Tcl_Size k;

	    for (k = 0; k < len; k++) {
		Tcl_Size pos = lo + k, d = pos / MP_DIGIT_BIT;

		if (d < bp->used
			&& ((bp->dp[d] >> (pos % MP_DIGIT_BIT)) & 1)) {
		    u |= (Tcl_WideUInt) 1 << k;
		}
	    }
	    if (u <= (Tcl_WideUInt) WIDE_MAX) {
		*resultPtr = Tcl_NewWideIntObj((Tcl_WideInt) u);
		return TCL_OK;
	    }
	}
    }
    if (Tcl_GetBignumFromObj(interp, content, &big)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    MPOK(mp_init(&q));
    MPOK(mp_init(&r));
    MPOK(mp_div_2d(&big, (int) lo, &q, NULL));
    MPOK(mp_mod_2d(&q, (int) len, &r));
    mp_clear(&big);
    mp_clear(&q);
    *resultPtr = Tcl_NewBignumObj(&r);	/* r est repris */
    return TCL_OK;
}

/* value avec les len bits à partir de lo remplacés par bits (0 <= bits <
 * 2^len, sinon erreur). */
int
TclBitsPut(
    Tcl_Interp *interp,
    Tcl_Obj *value,
    Tcl_Size lo,
    Tcl_Size len,
    Tcl_Obj *bits,
    Tcl_Obj **resultPtr)
{
    mp_int big, nb, cur, tmp, res;
    int fits;

    if (Tcl_GetBignumFromObj(interp, TCL_ANNOT_CONTENT(value), &big)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    if (Tcl_GetBignumFromObj(interp, TCL_ANNOT_CONTENT(bits), &nb)
	    != TCL_OK) {
	mp_clear(&big);
	return TCL_ERROR;
    }
    fits = !mp_isneg(&nb) && (Tcl_Size) mp_count_bits(&nb) <= len;
    if (!fits) {
	ERR(interp, "BITS", "value \"%s\" does not fit in %" TCL_SIZE_MODIFIER
		"d bit%s", Tcl_GetString(bits), len, (len == 1) ? "" : "s");
	mp_clear(&big);
	mp_clear(&nb);
	return TCL_ERROR;
    }
    MPOK(mp_init(&cur));
    MPOK(mp_init(&tmp));
    MPOK(mp_init(&res));
    MPOK(mp_div_2d(&big, (int) lo, &tmp, NULL));
    MPOK(mp_mod_2d(&tmp, (int) len, &cur));		/* anciens bits */
    MPOK(mp_mul_2d(&cur, (int) lo, &tmp));		/* ... à leur place */
    MPOK(mp_sub(&big, &tmp, &res));			/* effacés */
    MPOK(mp_mul_2d(&nb, (int) lo, &tmp));		/* nouveaux bits à leur place */
    MPOK(mp_add(&res, &tmp, &cur));
    mp_clear(&big);
    mp_clear(&nb);
    mp_clear(&tmp);
    mp_clear(&res);
    *resultPtr = Tcl_NewBignumObj(&cur);	/* cur est repris */
    return TCL_OK;
}

/*
 * 23/11 : écrire UN bit sur place, dans un grand entier que personne
 * d'autre ne tient (la variable d'un bitarray). WIDTHDIGITS : la taille
 * visée (les chiffres de la largeur du bitarray), pour ne pas réallouer à
 * chaque bit plus haut. Rend 0 si ce n'est pas possible (l'appelant prend
 * alors le chemin ordinaire, qui copie).
 */
int
TclBitsSetInPlace(
    Tcl_Obj *v,
    Tcl_Size lo,
    int bit,
    Tcl_Size widthDigits)
{
    mp_int big, *bp;
    int payload;
    Tcl_Size d, k;

    if (v->typePtr != &tclBignumType || Tcl_IsShared(v) || lo < 0) {
	return 0;
    }
    payload = (int) PTR2INT(v->internalRep.twoPtrValue.ptr2);
    if (payload == -1) {
	bp = (mp_int *) v->internalRep.twoPtrValue.ptr1;
    } else {
	TclUnpackBignum(v, big);
	bp = &big;
    }
    if (mp_isneg(bp)) {
	return 0;
    }
    d = lo / MP_DIGIT_BIT;
    if (bit) {
	if (d >= bp->alloc) {
	    Tcl_Size want = d + 1;

	    if (want < 2 * (Tcl_Size) bp->alloc) {
		want = 2 * (Tcl_Size) bp->alloc;
	    }
	    if (widthDigits > d && want > widthDigits) {
		want = widthDigits;
	    }
	    if (want > INT_MAX || mp_grow(bp, (int) want) != MP_OKAY) {
		return 0;
	    }
	}
	for (k = bp->used; k <= d; k++) {
	    bp->dp[k] = 0;
	}
	if (d >= bp->used) {
	    bp->used = (int) d + 1;
	}
	bp->dp[d] |= (mp_digit) 1 << (lo % MP_DIGIT_BIT);
	bp->sign = MP_ZPOS;
    } else if (d < bp->used) {
	bp->dp[d] &= ~((mp_digit) 1 << (lo % MP_DIGIT_BIT));
	while (bp->used > 0 && bp->dp[bp->used - 1] == 0) {
	    bp->used--;
	}
	if (bp->used == 0) {
	    bp->sign = MP_ZPOS;
	}
    }
    if (payload != -1) {
	/* la forme rangée dans l'objet (chiffres, taille) a pu changer */
	TclSetBignumInternalRep(v, bp);
    }
    TclInvalidateStringRep(v);
    return 1;
}

/*
 * 23/11 : les bits lo, lo+step, ... (count bits ; step peut être négatif,
 * pour msb0) mis à BIT, sur place, comme TclBitsSetInPlace. 0 si ce n'est
 * pas possible (rien n'a alors été écrit).
 */
int
TclBitsFillStride(
    Tcl_Obj *v,
    Tcl_Size lo,
    Tcl_Size step,
    Tcl_Size count,
    int bit,
    Tcl_Size widthDigits)
{
    mp_int big, *bp;
    int payload;
    Tcl_Size k, pos, top, bot, d;

    if (v->typePtr != &tclBignumType || Tcl_IsShared(v) || count <= 0) {
	return count == 0 && v->typePtr == &tclBignumType;
    }
    top = (step >= 0) ? lo + (count - 1) * step : lo;
    bot = (step >= 0) ? lo : lo + (count - 1) * step;
    if (bot < 0) {
	return 0;
    }
    payload = (int) PTR2INT(v->internalRep.twoPtrValue.ptr2);
    if (payload == -1) {
	bp = (mp_int *) v->internalRep.twoPtrValue.ptr1;
    } else {
	TclUnpackBignum(v, big);
	bp = &big;
    }
    if (mp_isneg(bp)) {
	return 0;
    }
    if (bit) {
	d = top / MP_DIGIT_BIT;
	if (d >= bp->alloc) {
	    Tcl_Size want = d + 1;

	    if (widthDigits > want) {
		want = widthDigits;
	    }
	    if (want > INT_MAX || mp_grow(bp, (int) want) != MP_OKAY) {
		return 0;
	    }
	}
	for (k = bp->used; k <= d; k++) {
	    bp->dp[k] = 0;
	}
	if (d >= bp->used) {
	    bp->used = (int) d + 1;
	}
	for (k = 0, pos = lo; k < count; k++, pos += step) {
	    bp->dp[pos / MP_DIGIT_BIT] |= (mp_digit) 1 << (pos % MP_DIGIT_BIT);
	}
	bp->sign = MP_ZPOS;
    } else {
	for (k = 0, pos = lo; k < count; k++, pos += step) {
	    if (pos / MP_DIGIT_BIT < bp->used) {
		bp->dp[pos / MP_DIGIT_BIT]
			&= ~((mp_digit) 1 << (pos % MP_DIGIT_BIT));
	    }
	}
	while (bp->used > 0 && bp->dp[bp->used - 1] == 0) {
	    bp->used--;
	}
	if (bp->used == 0) {
	    bp->sign = MP_ZPOS;
	}
    }
    if (payload != -1) {
	TclSetBignumInternalRep(v, bp);
    }
    TclInvalidateStringRep(v);
    return 1;
}

/*
 * 23/11 : les bits lo, lo+step, ... (count bits) recueillis en un entier :
 * le k-ième va en position k, ou count-1-k si REVERSE (msb0).
 */
int
TclBitsGather(
    Tcl_Interp *interp,
    Tcl_Obj *value,
    Tcl_Size lo,
    Tcl_Size step,
    Tcl_Size count,
    int reverse,
    Tcl_Obj **resultPtr)
{
    mp_int big, res;
    Tcl_Size k, pos, q;

    if (Tcl_GetBignumFromObj(interp, TCL_ANNOT_CONTENT(value), &big)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    if (mp_isneg(&big) || count > (Tcl_Size) INT_MAX - MP_DIGIT_BIT
	    || mp_init_size(&res, (int) (count / MP_DIGIT_BIT + 1))
	    != MP_OKAY) {
	mp_clear(&big);
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "bits of a negative or too large value", -1));
	}
	return TCL_ERROR;
    }
    res.used = (int) (count / MP_DIGIT_BIT + 1);
    for (k = 0; k < res.used; k++) {
	res.dp[k] = 0;
    }
    for (k = 0, pos = lo; k < count; k++, pos += step) {
	if (pos >= 0 && pos / MP_DIGIT_BIT < big.used
		&& (big.dp[pos / MP_DIGIT_BIT] >> (pos % MP_DIGIT_BIT)) & 1) {
	    q = reverse ? count - 1 - k : k;
	    res.dp[q / MP_DIGIT_BIT] |= (mp_digit) 1 << (q % MP_DIGIT_BIT);
	}
    }
    mp_clamp(&res);
    mp_clear(&big);
    *resultPtr = Tcl_NewBignumObj(&res);
    return TCL_OK;
}

/*
 * 23/11 : écrire les bits lo, lo+step, ... (count) de VALUE : tous à FILL
 * (PATTERN NULL), ou le k-ième au bit k de PATTERN (count-1-k si REVERSE).
 * *resultPtr : un entier neuf.
 */
int
TclBitsPutStride(
    Tcl_Interp *interp,
    Tcl_Obj *value,
    Tcl_Size lo,
    Tcl_Size step,
    Tcl_Size count,
    int reverse,
    Tcl_Obj *pattern,
    int fill,
    Tcl_Size widthDigits,
    Tcl_Obj **resultPtr)
{
    Tcl_Obj *nv = TclBitsNewWorkObj(value, widthDigits);
    mp_int pat;
    Tcl_Size k, q;

    if (nv == NULL) {
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "bits of a negative or too large value", -1));
	}
	return TCL_ERROR;
    }
    if (pattern == NULL) {
	TclBitsFillStride(nv, lo, step, count, fill, widthDigits);
	*resultPtr = nv;
	return TCL_OK;
    }
    if (Tcl_GetBignumFromObj(interp, TCL_ANNOT_CONTENT(pattern), &pat)
	    != TCL_OK) {
	Tcl_DecrRefCount(nv);
	return TCL_ERROR;
    }
    if (mp_isneg(&pat)) {
	mp_clear(&pat);
	Tcl_DecrRefCount(nv);
	Tcl_SetObjResult(interp, Tcl_NewStringObj(
		"bits of a negative value", -1));
	return TCL_ERROR;
    }
    for (k = 0; k < count; k++) {
	int bit;

	q = reverse ? count - 1 - k : k;
	bit = q / MP_DIGIT_BIT < pat.used
		&& ((pat.dp[q / MP_DIGIT_BIT] >> (q % MP_DIGIT_BIT)) & 1);
	TclBitsSetInPlace(nv, lo + k * step, bit, widthDigits);
    }
    mp_clear(&pat);
    *resultPtr = nv;
    return TCL_OK;
}

/*
 * 23/11 : un contenu neuf pour l'écriture sur place : un grand entier (même
 * petit : il ne sera pas ramené à un entier machine), à la taille visée.
 * NULL si la valeur n'est pas un entier >= 0.
 */
Tcl_Obj *
TclBitsNewWorkObj(
    Tcl_Obj *value,
    Tcl_Size widthDigits)
{
    mp_int big;
    Tcl_Obj *o;

    if (Tcl_GetBignumFromObj(NULL, TCL_ANNOT_CONTENT(value), &big)
	    != TCL_OK) {
	return NULL;
    }
    if (mp_isneg(&big) || widthDigits > 0x7FFF
	    || (widthDigits > big.alloc
		&& mp_grow(&big, (int) widthDigits) != MP_OKAY)) {
	mp_clear(&big);
	return NULL;
    }
    o = Tcl_NewObj();
    TclInvalidateStringRep(o);
    TclSetBignumInternalRep(o, &big);
    return o;
}

/* popcount(x) : nombre de bits à 1 d'un entier >= 0. */
int
TclTypePopcountCmd(
    TCL_UNUSED(void *),
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const objv[])
{
    mp_int big, q;
    Tcl_WideInt count = 0;
    void *cd;
    int nt;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "value");
	return TCL_ERROR;
    }
    /* 23/11 : sans copie ni divisions (avant : O(n²) pour n bits) */
    if (Tcl_GetNumberFromObj(NULL, TCL_ANNOT_CONTENT(objv[1]), &cd, &nt)
	    == TCL_OK && (nt == TCL_NUMBER_INT || nt == TCL_NUMBER_BIG)) {
	if (nt == TCL_NUMBER_INT && *(Tcl_WideInt *) cd >= 0) {
	    Tcl_WideUInt w = (Tcl_WideUInt) *(Tcl_WideInt *) cd;

	    while (w != 0) {
		w &= w - 1;
		count++;
	    }
	    Tcl_SetObjResult(interp, Tcl_NewWideIntObj(count));
	    return TCL_OK;
	}
	if (nt == TCL_NUMBER_BIG && !mp_isneg((mp_int *) cd)) {
	    const mp_int *bp = (const mp_int *) cd;
	    int k;

	    for (k = 0; k < bp->used; k++) {
		mp_digit w = bp->dp[k];

		while (w != 0) {
		    w &= w - 1;
		    count++;
		}
	    }
	    Tcl_SetObjResult(interp, Tcl_NewWideIntObj(count));
	    return TCL_OK;
	}
    }
    if (Tcl_GetBignumFromObj(interp, TCL_ANNOT_CONTENT(objv[1]), &big)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    if (mp_isneg(&big)) {
	mp_clear(&big);
	Tcl_SetObjResult(interp, Tcl_NewStringObj(
		"popcount needs a non-negative integer", TCL_AUTO_LENGTH));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "BITS", (char *) NULL);
	return TCL_ERROR;
    }
    MPOK(mp_init(&q));
    while (!mp_iszero(&big)) {
	mp_int r;
	Tcl_WideUInt w;

	MPOK(mp_init(&r));
	MPOK(mp_mod_2d(&big, 64, &r));
	w = mp_get_mag_u64(&r);
	mp_clear(&r);
	while (w != 0) {
	    w &= w - 1;
	    count++;
	}
	MPOK(mp_div_2d(&big, 64, &q, NULL));
	mp_exch(&big, &q);
    }
    mp_clear(&big);
    mp_clear(&q);
    Tcl_SetObjResult(interp, Tcl_NewWideIntObj(count));
    return TCL_OK;
}

/* bitlen(x) : largeur d'un bitarray, sinon nombre de bits de |x|. */
int
TclTypeBitlenCmd(
    TCL_UNUSED(void *),
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const objv[])
{
    mp_int big;
    TclType *tp = NULL;
    Tcl_WideInt n;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "value");
	return TCL_ERROR;
    }
    if (TclAnnotInfo(objv[1], NULL, &tp, NULL, NULL) == 1
	    && tp->bitWidth > 0) {
	Tcl_SetObjResult(interp, Tcl_NewWideIntObj(tp->bitWidth));
	return TCL_OK;
    }
    if (Tcl_GetBignumFromObj(interp, TCL_ANNOT_CONTENT(objv[1]), &big)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    n = mp_count_bits(&big);
    mp_clear(&big);
    Tcl_SetObjResult(interp, Tcl_NewWideIntObj(n));
    return TCL_OK;
}

/*
 * Garde contre la régression infinie : avec un type récursif comme
 * {int}leaf, {list.tree}node, la valeur "x" est une liste d'UN élément, qui
 * est "x" lui-même, et la validation redescendrait sans fin. Si le même
 * (type, texte) est déjà en cours de validation plus haut, la valeur n'a pas
 * de décomposition finie : on la refuse.
 */

/* ====================================================================
 * type {c!}export T ?T ...? : en-tête C produit depuis les types
 * ====================================================================
 *
 * Un typedef par type nommé, dans l'ordre des dépendances ; produits en
 * struct, sommes de littéraux en enum, sommes en struct {int tag; union},
 * S($champ) en union seule, list(N).T en tableau, list($n).T final en
 * membre flexible ; string, list.T, dict et liens en Tcl_Obj *. Chaque
 * struct est suivi de _Static_assert sur sizeof et offsetof, calculés ici
 * avec les alignements de TclTypeAbiAlign : si le compilateur de
 * l'extension range autrement, la compilation échoue.
 */

typedef struct CGen {
    Tcl_Interp *interp;
    Tcl_DString defs;		/* les typedef, dans l'ordre */
    Tcl_HashTable done;		/* TclType * -> CGenNamed * */
    int needTcl;
    int depth;
    TclType *self;		/* typedef en cours d'un scalaire ou tableau
				 * nommé : sa propre déclaration, pas son nom */
} CGen;

typedef struct CGenNamed {
    char *cname;
    size_t size, align;
    int flex;			/* finit par un membre flexible */
    int busy;			/* en cours (récursion) */
} CGenNamed;

static size_t
CAlignUp(size_t x, size_t a)
{
    return (x + a - 1) / a * a;
}

/* Nom C : ASCII, accents usuels translittérés, le reste en "_". */
static void
CIdent(const char *s, Tcl_DString *ds)
{
    static const char *const kw[] = {
	"auto", "break", "case", "char", "const", "continue", "default", "do",
	"double", "else", "enum", "extern", "float", "for", "goto", "if",
	"inline", "int", "long", "register", "restrict", "return", "short",
	"signed", "sizeof", "static", "struct", "switch", "typedef", "union",
	"unsigned", "void", "volatile", "while", "bool", "true", "false", NULL
    };
    Tcl_Size start = Tcl_DStringLength(ds);
    const unsigned char *p = (const unsigned char *) s;
    int i;

    while (p[0] == ':' && p[1] == ':') {
	p += 2;			/* v16u : ::geom::point -> geom_point */
    }
    if (*p >= '0' && *p <= '9') {
	Tcl_DStringAppend(ds, "_", 1);
    }
    while (*p) {
	if (p[0] == ':' && p[1] == ':') {
	    Tcl_DStringAppend(ds, "_", 1);
	    p += 2;
	    continue;
	}
	if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')
		|| (*p >= '0' && *p <= '9') || *p == '_') {
	    Tcl_DStringAppend(ds, (const char *) p, 1);
	    p++;
	} else if (*p == 0xC3 && p[1] != 0) {
	    static const char map[] =	/* U+00C0 .. U+00FF */
		"AAAAAAACEEEEIIII_NOOOOO_OUUUUY__aaaaaaaceeeeiiii_nooooo_ouuuuy_y";
	    unsigned c = p[1];
	    char ch = (c >= 0x80 && c <= 0xBF) ? map[c - 0x80 + 0] : '_';

	    if (c >= 0x80 && c <= 0xBF) {
		ch = map[(c - 0x80) + 0];
	    }
	    Tcl_DStringAppend(ds, &ch, 1);
	    p += 2;
	} else {
	    Tcl_DStringAppend(ds, "_", 1);
	    p++;
	    while ((*p & 0xC0) == 0x80) {
		p++;			/* reste d'un caractère UTF-8 */
	    }
	}
    }
    for (i = 0; kw[i] != NULL; i++) {
	if (strcmp(Tcl_DStringValue(ds) + start, kw[i]) == 0) {
	    Tcl_DStringAppend(ds, "_", 1);
	    break;
	}
    }
}

/* Un type à nommer (typedef) : défini par type def, sans paramètres. */
static int
CIsNamed(const TclType *tp)
{
    return tp->nominal && !tp->reserved && strchr(tp->name, '(') == NULL
	    && strchr(tp->name, '<') == NULL && tp->binTag == NULL;
}

static int CDecl(CGen *g, TclType *tp, const char *name, int last,
	Tcl_DString *out, size_t *sizePtr, size_t *alignPtr, int *flexPtr,
	const char *where);
static CGenNamed *CEmitNamed(CGen *g, TclType *tp);

static int
CErr(CGen *g, const char *where, const char *msg, const char *tname)
{
    Tcl_SetObjResult(g->interp, Tcl_ObjPrintf("type {c!}export: %s%s%s%s", where,
	    *where ? ": " : "", msg, tname ? tname : ""));
    Tcl_SetErrorCode(g->interp, "TCL", "TYPE", "C", (char *) NULL);
    return TCL_ERROR;
}

/* Scalaire : texte du type C, taille, alignement ; 0 si ce n'en est pas un,
 * -1 après une erreur. */
static int
CScalar(CGen *g, const TclType *tp, Tcl_DString *base, size_t *sz,
	size_t *al, const char *where)
{
    union { uint16_t u; unsigned char c[2]; } bo;
    int native;

    bo.u = 1;
    native = bo.c[0] ? TCLBIN_LE : TCLBIN_BE;
    if (tp->kind != TCLT_INT && tp->kind != TCLT_DOUBLE) {
	return 0;
    }
    if (tp->binEnd != TCLBIN_AUTO && tp->binEnd != native) {
	CErr(g, where, "the byte order differs from this machine's: ",
		tp->name);
	return -1;
    }
    if (tp->bitWidth != 0) {
	CErr(g, where, "a bitarray has no C struct form: ", tp->name);
	return -1;
    }
    if (tp->kind == TCLT_DOUBLE) {
	int b = (tp->binKind == TCLBIN_FLOAT) ? (int) tp->binSize * 8 : 64;

	Tcl_DStringAppend(base, b == 32 ? "float" : "double", -1);
	*sz = (size_t) b / 8;
	*al = (size_t) TclTypeAbiAlign(1, b);
	return 1;
    }
    if ((tp->binKind == TCLBIN_SINT || tp->binKind == TCLBIN_UINT)
	    && (tp->binSize == 1 || tp->binSize == 2 || tp->binSize == 4
		|| tp->binSize == 8)) {
	char buf[16];

	snprintf(buf, sizeof(buf), "%sint%d_t",
		tp->binKind == TCLBIN_UINT ? "u" : "", (int) tp->binSize * 8);
	Tcl_DStringAppend(base, buf, -1);
	*sz = (size_t) tp->binSize;
	*al = (size_t) TclTypeAbiAlign(0, (int) tp->binSize * 8);
	return 1;
    }
    CErr(g, where, "int has no fixed size in C: use int(s,n) or int(u,n) "
	    "with n = 8, 16, 32 or 64, not ", tp->name);
    return -1;
}

/* Corps d'un struct pour un produit ; rend taille, alignement, flex. */
static int
CStructBody(CGen *g, TclType *tp, Tcl_DString *out, size_t *sz, size_t *al,
	int *flex, Tcl_DString *asserts, const char *cname, const char *prefix)
{
    size_t off = 0, align = 1;
    Tcl_Size i;
    int fl = 0;

    Tcl_DStringAppend(out, "struct {\n", -1);
    for (i = 0; i < tp->nfields; i++) {
	Tcl_DString fn, decl, where;
	size_t fs, fa;
	int ff = 0;

	Tcl_DStringInit(&fn);
	Tcl_DStringInit(&decl);
	Tcl_DStringInit(&where);
	CIdent(Tcl_GetString(tp->fields[i].name), &fn);
	Tcl_DStringAppend(&where, tp->name, -1);
	Tcl_DStringAppend(&where, ".", 1);
	Tcl_DStringAppend(&where, Tcl_GetString(tp->fields[i].name), -1);
	if (CDecl(g, tp->fields[i].type, Tcl_DStringValue(&fn),
		i == tp->nfields - 1, &decl, &fs, &fa, &ff,
		Tcl_DStringValue(&where)) != TCL_OK) {
	    Tcl_DStringFree(&fn);
	    Tcl_DStringFree(&decl);
	    Tcl_DStringFree(&where);
	    return TCL_ERROR;
	}
	off = CAlignUp(off, fa);
	if (fa > align) {
	    align = fa;
	}
	Tcl_DStringAppend(out, "    ", 4);
	Tcl_DStringAppend(out, Tcl_DStringValue(&decl), -1);
	Tcl_DStringAppend(out, ";\n", 2);
	if (asserts != NULL) {
	    char buf[64];

	    snprintf(buf, sizeof(buf), "%llu", (unsigned long long) off);
	    Tcl_DStringAppend(asserts, "_Static_assert(offsetof(", -1);
	    Tcl_DStringAppend(asserts, cname, -1);
	    Tcl_DStringAppend(asserts, ", ", 2);
	    Tcl_DStringAppend(asserts, prefix, -1);
	    Tcl_DStringAppend(asserts, Tcl_DStringValue(&fn), -1);
	    Tcl_DStringAppend(asserts, ") == ", -1);
	    Tcl_DStringAppend(asserts, buf, -1);
	    Tcl_DStringAppend(asserts, ", \"", 3);
	    Tcl_DStringAppend(asserts, Tcl_DStringValue(&where), -1);
	    Tcl_DStringAppend(asserts, ": offset\");\n", -1);
	}
	off += fs;
	fl = ff;
	Tcl_DStringFree(&fn);
	Tcl_DStringFree(&decl);
	Tcl_DStringFree(&where);
    }
    Tcl_DStringAppend(out, "}", 1);
    *sz = CAlignUp(off, align);
    *al = align;
    *flex = fl;
    return TCL_OK;
}

/* Une somme : enum (littéraux seuls), union (S($champ)), ou struct
 * {int tag; union}. Les noms de variantes en énumérateurs NOM_variante. */
static int
CSumBody(CGen *g, TclType *tp, const char *cname, Tcl_DString *out,
	size_t *sz, size_t *al, const char *where)
{
    Tcl_Size i;
    int lits = 1, unionOnly = (tp->binTag != NULL);
    size_t us = 0, ua = 1;
    Tcl_DString un;

    for (i = 0; i < tp->nfields; i++) {
	if (tp->fields[i].type != NULL) {
	    lits = 0;
	}
    }
    if (lits) {
	Tcl_DStringAppend(out, "enum {", -1);
	for (i = 0; i < tp->nfields; i++) {
	    Tcl_DStringAppend(out, i ? ", " : " ", -1);
	    CIdent(cname, out);
	    Tcl_DStringAppend(out, "_", 1);
	    CIdent(Tcl_GetString(tp->fields[i].literal), out);
	}
	Tcl_DStringAppend(out, " }", -1);
	*sz = sizeof(int);
	*al = (size_t) TclTypeAbiAlign(0, 32);
	return TCL_OK;
    }
    Tcl_DStringInit(&un);
    Tcl_DStringAppend(&un, "union {\n", -1);
    for (i = 0; i < tp->nfields; i++) {
	Tcl_DString fn, decl;
	size_t fs, fa;
	int ff = 0;
	char vbuf[32];

	if (tp->fields[i].type == NULL) {
	    continue;			/* variante littérale : la balise seule */
	}
	Tcl_DStringInit(&fn);
	Tcl_DStringInit(&decl);
	if (tp->fields[i].name != NULL) {
	    CIdent(Tcl_GetString(tp->fields[i].name), &fn);
	} else {
	    snprintf(vbuf, sizeof(vbuf), "v%d", (int) i + 1);
	    Tcl_DStringAppend(&fn, vbuf, -1);
	}
	if (CDecl(g, tp->fields[i].type, Tcl_DStringValue(&fn), 0, &decl,
		&fs, &fa, &ff, where) != TCL_OK) {
	    Tcl_DStringFree(&fn);
	    Tcl_DStringFree(&decl);
	    Tcl_DStringFree(&un);
	    return TCL_ERROR;
	}
	Tcl_DStringAppend(&un, "        ", -1);
	Tcl_DStringAppend(&un, Tcl_DStringValue(&decl), -1);
	Tcl_DStringAppend(&un, ";\n", 2);
	if (fs > us) {
	    us = fs;
	}
	if (fa > ua) {
	    ua = fa;
	}
	Tcl_DStringFree(&fn);
	Tcl_DStringFree(&decl);
    }
    Tcl_DStringAppend(&un, "    }", -1);
    us = CAlignUp(us, ua);
    if (unionOnly) {
	/* S($champ) : la variante est donnée par le champ frère */
	Tcl_DStringAppend(out, Tcl_DStringValue(&un), -1);
	*sz = us;
	*al = ua;
    } else {
	size_t ta = (size_t) TclTypeAbiAlign(0, 32);
	size_t uoff = CAlignUp(sizeof(int), ua);

	Tcl_DStringAppend(out, "struct {\n    int tag;    /* ", -1);
	for (i = 0; i < tp->nfields; i++) {
	    Tcl_DStringAppend(out, i ? ", " : "", -1);
	    CIdent(cname, out);
	    Tcl_DStringAppend(out, "_", 1);
	    if (tp->fields[i].name != NULL) {
		CIdent(Tcl_GetString(tp->fields[i].name), out);
	    } else if (tp->fields[i].literal != NULL) {
		CIdent(Tcl_GetString(tp->fields[i].literal), out);
	    } else {
		char vbuf[32];

		snprintf(vbuf, sizeof(vbuf), "v%d", (int) i + 1);
		Tcl_DStringAppend(out, vbuf, -1);
	    }
	}
	Tcl_DStringAppend(out, " */\n    ", -1);
	Tcl_DStringAppend(out, Tcl_DStringValue(&un), -1);
	Tcl_DStringAppend(out, " u;\n}", -1);
	*al = ua > ta ? ua : ta;
	*sz = CAlignUp(uoff + us, *al);
    }
    Tcl_DStringFree(&un);
    return TCL_OK;
}

/* Déclaration "TYPE nom[...]" d'un champ (ou d'une variante). */
static int
CDecl(CGen *g, TclType *tp, const char *name, int last, Tcl_DString *out,
	size_t *sz, size_t *al, int *flex, const char *where)
{
    int r, isSelf = (tp == g->self);

    g->self = NULL;
    *flex = 0;
    if (++g->depth > 64) {
	g->depth--;
	return CErr(g, where, "type nested too deeply", NULL);
    }
    if (tp->kind == TCLT_LIST && tp->binDyn == NULL && tp->arity < 0
	    && CIsNamed(tp) && !isSelf) {
	goto pointer;			/* list.T nommé : Tcl_Obj * */
    }
    if (!isSelf && CIsNamed(tp) && tp->kind != TCLT_STRING && tp->kind != TCLT_VAR
	    && tp->kind != TCLT_DICT) {
	CGenNamed *nm = CEmitNamed(g, tp);

	if (nm == NULL) {
	    g->depth--;
	    return TCL_ERROR;
	}
	if (nm->busy) {
	    g->depth--;
	    return CErr(g, where, "a recursive type needs a pointer, which "
		    "the C export does not make yet: ", tp->name);
	}
	Tcl_DStringAppend(out, nm->cname, -1);
	Tcl_DStringAppend(out, " ", 1);
	Tcl_DStringAppend(out, name, -1);
	*sz = nm->size;
	*al = nm->align;
	*flex = nm->flex;
	g->depth--;
	return TCL_OK;
    }
    {
	Tcl_DString base;

	Tcl_DStringInit(&base);
	r = CScalar(g, tp, &base, sz, al, where);
	if (r != 0) {
	    if (r > 0) {
		Tcl_DStringAppend(out, Tcl_DStringValue(&base), -1);
		Tcl_DStringAppend(out, " ", 1);
		Tcl_DStringAppend(out, name, -1);
	    }
	    Tcl_DStringFree(&base);
	    g->depth--;
	    return r > 0 ? TCL_OK : TCL_ERROR;
	}
	Tcl_DStringFree(&base);
    }
    switch (tp->kind) {
    case TCLT_STRING:
	if ((tp->binKind == TCLBIN_STR || tp->binKind == TCLBIN_BYTES)
		&& tp->binDyn == NULL && tp->binSize > 0) {
	    char buf[48];

	    snprintf(buf, sizeof(buf), "[%lld]", (long long) tp->binSize);
	    Tcl_DStringAppend(out, tp->binKind == TCLBIN_BYTES ? "uint8_t "
		    : "char ", -1);
	    Tcl_DStringAppend(out, name, -1);
	    Tcl_DStringAppend(out, buf, -1);
	    *sz = (size_t) tp->binSize;
	    *al = 1;
	    g->depth--;
	    return TCL_OK;
	}
	goto pointer;
    case TCLT_DICT:
    case TCLT_VAR:
	goto pointer;
    case TCLT_LIST: {
	Tcl_DString inner, suffix;
	size_t es, ea;
	int ef;

	if (tp->arity < 0 && tp->binDyn == NULL) {
	    goto pointer;
	}
	if (tp->binDyn != NULL && !last) {
	    g->depth--;
	    return CErr(g, where, "a list whose length depends on another "
		    "field is a flexible array member, so it must be the last "
		    "field", NULL);
	}
	Tcl_DStringInit(&suffix);
	if (tp->binDyn != NULL) {
	    Tcl_DStringAppend(&suffix, "[]", 2);
	} else {
	    char buf[32];

	    snprintf(buf, sizeof(buf), "[%lld]", (long long) tp->arity);
	    Tcl_DStringAppend(&suffix, buf, -1);
	}
	Tcl_DStringInit(&inner);
	Tcl_DStringAppend(&inner, name, -1);
	Tcl_DStringAppend(&inner, Tcl_DStringValue(&suffix), -1);
	if (CDecl(g, tp->elem, Tcl_DStringValue(&inner), 0, out, &es, &ea,
		&ef, where) != TCL_OK) {
	    Tcl_DStringFree(&inner);
	    Tcl_DStringFree(&suffix);
	    g->depth--;
	    return TCL_ERROR;
	}
	Tcl_DStringFree(&inner);
	Tcl_DStringFree(&suffix);
	if (ef) {
	    g->depth--;
	    return CErr(g, where, "an array of structs ending in a flexible "
		    "member is not valid C", NULL);
	}
	*sz = (tp->binDyn != NULL) ? 0 : es * (size_t) tp->arity;
	*al = ea;
	*flex = (tp->binDyn != NULL);
	g->depth--;
	return TCL_OK;
    }
    case TCLT_PRODUCT: {
	int ff;

	if (CStructBody(g, tp, out, sz, al, &ff, NULL, NULL, NULL) != TCL_OK) {
	    g->depth--;
	    return TCL_ERROR;
	}
	Tcl_DStringAppend(out, " ", 1);
	Tcl_DStringAppend(out, name, -1);
	*flex = ff;
	g->depth--;
	return TCL_OK;
    }
    case TCLT_SUM: {
	Tcl_DString cn;

	Tcl_DStringInit(&cn);
	CIdent(name, &cn);
	if (CSumBody(g, tp, Tcl_DStringValue(&cn), out, sz, al, where)
		!= TCL_OK) {
	    Tcl_DStringFree(&cn);
	    g->depth--;
	    return TCL_ERROR;
	}
	Tcl_DStringFree(&cn);
	Tcl_DStringAppend(out, " ", 1);
	Tcl_DStringAppend(out, name, -1);
	g->depth--;
	return TCL_OK;
    }
    default:
	break;
    }
  pointer:
    g->needTcl = 1;
    Tcl_DStringAppend(out, "Tcl_Obj *", -1);
    Tcl_DStringAppend(out, name, -1);
    Tcl_DStringAppend(out, "    /* ", -1);
    Tcl_DStringAppend(out, tp->name, -1);
    Tcl_DStringAppend(out, " */", -1);
    *sz = sizeof(void *);
    *al = (size_t) TclTypeAbiAlign(0, 0);
    g->depth--;
    return TCL_OK;
}

/* Valeurs par défaut en initialiseur C : seulement si chaque champ en a
 * une qui s'écrit en C (un nombre), produits imbriqués compris. */
static int
CInit(TclType *tp, Tcl_DString *out)
{
    Tcl_Size i;

    if (tp->kind != TCLT_PRODUCT) {
	return 0;
    }
    Tcl_DStringAppend(out, "{", 1);
    for (i = 0; i < tp->nfields; i++) {
	TclType *ft = tp->fields[i].type;
	double dv;

	Tcl_DStringAppend(out, i ? ", " : " ", -1);
	if (ft->kind == TCLT_PRODUCT && tp->fields[i].defval == NULL) {
	    if (!CInit(ft, out)) {
		return 0;
	    }
	    continue;
	}
	if (tp->fields[i].defval == NULL
		|| (ft->kind != TCLT_INT && ft->kind != TCLT_DOUBLE)
		|| Tcl_GetDoubleFromObj(NULL, tp->fields[i].defval, &dv)
			!= TCL_OK) {
	    return 0;
	}
	Tcl_DStringAppend(out, Tcl_GetString(tp->fields[i].defval), -1);
    }
    Tcl_DStringAppend(out, " }", 2);
    return 1;
}

static CGenNamed *
CEmitNamed(CGen *g, TclType *tp)
{
    Tcl_HashEntry *h;
    CGenNamed *nm;
    Tcl_DString cn, body, asserts;
    int isNew, flex = 0;
    size_t sz = 0, al = 1;

    h = Tcl_CreateHashEntry(&g->done, (char *) tp, &isNew);
    if (!isNew) {
	return (CGenNamed *) Tcl_GetHashValue(h);
    }
    nm = (CGenNamed *) Tcl_Alloc(sizeof(CGenNamed));
    memset(nm, 0, sizeof(*nm));
    Tcl_SetHashValue(h, nm);
    Tcl_DStringInit(&cn);
    {
	/*
	 * v16u : le nom C d'un type d'un espace de noms est son dernier mot
	 * (::math::geometry::point -> point), comme namespace tail ; si un
	 * autre type déjà exporté a le même, le nom qualifié
	 * (math_geometry_point).
	 */
	const char *tail = tp->name, *q;
	Tcl_HashSearch hs;
	Tcl_HashEntry *e;

	for (q = tp->name; q[0] != '\0'; q++) {
	    if (q[0] == ':' && q[1] == ':') {
		tail = q + 2;
	    }
	}
	CIdent(tail, &cn);
	for (e = Tcl_FirstHashEntry(&g->done, &hs); tail != tp->name
		&& e != NULL; e = Tcl_NextHashEntry(&hs)) {
	    CGenNamed *o = (CGenNamed *) Tcl_GetHashValue(e);

	    if (o != nm && o->cname != NULL
		    && strcmp(o->cname, Tcl_DStringValue(&cn)) == 0) {
		Tcl_DStringSetLength(&cn, 0);
		CIdent(tp->name, &cn);
		break;
	    }
	}
    }
    nm->cname = (char *) Tcl_Alloc(Tcl_DStringLength(&cn) + 1);
    strcpy(nm->cname, Tcl_DStringValue(&cn));
    nm->busy = 1;
    Tcl_DStringInit(&body);
    Tcl_DStringInit(&asserts);
    if (tp->kind == TCLT_PRODUCT) {
	if (CStructBody(g, tp, &body, &sz, &al, &flex, &asserts, nm->cname, "")
		!= TCL_OK) {
	    goto fail;
	}
    } else if (tp->kind == TCLT_SUM) {
	if (CSumBody(g, tp, nm->cname, &body, &sz, &al, tp->name) != TCL_OK) {
	    goto fail;
	}
    } else {
	/* scalaire, tableau : typedef de la déclaration */
	g->self = (tp->under != NULL && tp->kind != TCLT_LIST) ? tp->under : tp;
	if (CDecl(g, tp->under != NULL && tp->kind != TCLT_LIST ? tp->under : tp,
		nm->cname, 1, &body, &sz, &al, &flex, tp->name) != TCL_OK) {
	    goto fail;
	}
	if (flex) {
	    CErr(g, tp->name, "a flexible array needs an enclosing struct",
		    NULL);
	    goto fail;
	}
    }
    Tcl_DStringAppend(&g->defs, "/* ", 3);
    Tcl_DStringAppend(&g->defs, tp->name, -1);
    Tcl_DStringAppend(&g->defs, " */\ntypedef ", -1);
    Tcl_DStringAppend(&g->defs, Tcl_DStringValue(&body), -1);
    if (tp->kind == TCLT_PRODUCT || tp->kind == TCLT_SUM) {
	Tcl_DStringAppend(&g->defs, " ", 1);
	Tcl_DStringAppend(&g->defs, nm->cname, -1);
    }
    Tcl_DStringAppend(&g->defs, ";\n", 2);
    {
	char buf[200];

	if (!flex) {
	    snprintf(buf, sizeof(buf), "_Static_assert(sizeof(%s) == %llu, "
		    "\"%s: size\");\n", nm->cname, (unsigned long long) sz,
		    nm->cname);
	} else {
	    snprintf(buf, sizeof(buf), "_Static_assert(sizeof(%s) >= %llu, "
		    "\"%s: size\");\n", nm->cname, (unsigned long long) sz,
		    nm->cname);
	}
	Tcl_DStringAppend(&g->defs, buf, -1);
    }
    Tcl_DStringAppend(&g->defs, Tcl_DStringValue(&asserts), -1);
    if (tp->kind == TCLT_PRODUCT) {
	Tcl_DString init;

	Tcl_DStringInit(&init);
	if (CInit(tp, &init)) {
	    Tcl_DStringAppend(&g->defs, "#define ", -1);
	    {
		const char *c;

		for (c = nm->cname; *c; c++) {
		    char u = (char) ((*c >= 'a' && *c <= 'z') ? *c - 32 : *c);

		    Tcl_DStringAppend(&g->defs, &u, 1);
		}
	    }
	    Tcl_DStringAppend(&g->defs, "_INIT ", -1);
	    Tcl_DStringAppend(&g->defs, Tcl_DStringValue(&init), -1);
	    Tcl_DStringAppend(&g->defs, "\n", 1);
	}
	Tcl_DStringFree(&init);
    }
    Tcl_DStringAppend(&g->defs, "\n", 1);
    nm->size = sz;
    nm->align = al;
    nm->flex = flex;
    nm->busy = 0;
    Tcl_DStringFree(&cn);
    Tcl_DStringFree(&body);
    Tcl_DStringFree(&asserts);
    return nm;

  fail:
    Tcl_DStringFree(&cn);
    Tcl_DStringFree(&body);
    Tcl_DStringFree(&asserts);
    return NULL;
}

int
TclTypeCCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    CGen g;
    Tcl_Size i;
    Tcl_HashSearch hs;
    Tcl_HashEntry *h;
    int rc = TCL_OK;
    Tcl_DString head;
    char buf[200];
    union { uint16_t u; unsigned char c[2]; } bo;

    if (objc < 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "type ?type ...?");
	return TCL_ERROR;
    }
    memset(&g, 0, sizeof(g));
    g.interp = interp;
    Tcl_DStringInit(&g.defs);
    Tcl_InitHashTable(&g.done, TCL_ONE_WORD_KEYS);
    for (i = 2; i < objc && rc == TCL_OK; i++) {
	Tcl_Size tl;
	const char *tt = Tcl_GetStringFromObj(objv[i], &tl);
	TclType *tp = TclTypeParse(interp, tt, tl);

	if (tp == NULL) {
	    rc = TCL_ERROR;
	} else if (!CIsNamed(tp)) {
	    rc = CErr(&g, "", "give names defined by type def, not ", tp->name);
	} else if (CEmitNamed(&g, tp) == NULL) {
	    rc = TCL_ERROR;
	}
    }
    if (rc == TCL_OK) {
	bo.u = 1;
	Tcl_DStringInit(&head);
	snprintf(buf, sizeof(buf), "/* Produit par type {c!}export : %s-endian, "
		"pointeurs de %d octets. Ne pas modifier : regénérer. */\n",
		bo.c[0] ? "little" : "big", (int) sizeof(void *));
	Tcl_DStringAppend(&head, buf, -1);
	Tcl_DStringAppend(&head, "#include <stdint.h>\n#include <stddef.h>\n",
		-1);
	/* les contrôles de taille sont des _Static_assert (C11) : un
	 * compilateur C99 sans en-tête qui le fournisse (tcc 0.9.27 sous
	 * Windows) reçoit l'équivalent, un tableau de taille négative */
	Tcl_DStringAppend(&head, "#if !defined(__cplusplus) && "
		"!defined(_Static_assert) \\\n"
		"\t&& (!defined(__STDC_VERSION__) || __STDC_VERSION__ < 201112L)\n"
		"#define TCLT_SA_CAT_(a, b) a##b\n"
		"#define TCLT_SA_CAT(a, b) TCLT_SA_CAT_(a, b)\n"
		"#define _Static_assert(c, m) typedef char "
		"TCLT_SA_CAT(tclt_static_assert_, __LINE__)[(c) ? 1 : -1]\n"
		"#endif\n", -1);
	if (g.needTcl) {
	    Tcl_DStringAppend(&head, "#include <tcl.h>\n", -1);
	}
	Tcl_DStringAppend(&head, "\n", 1);
	Tcl_DStringAppend(&head, Tcl_DStringValue(&g.defs), -1);
	Tcl_DStringResult(interp, &head);
    }
    for (h = Tcl_FirstHashEntry(&g.done, &hs); h; h = Tcl_NextHashEntry(&hs)) {
	CGenNamed *nm = (CGenNamed *) Tcl_GetHashValue(h);

	Tcl_Free(nm->cname);
	Tcl_Free(nm);
    }
    Tcl_DeleteHashTable(&g.done);
    Tcl_DStringFree(&g.defs);
    return rc;
}

/* Taille ou nombre : entier, {prefix R} ou {expr TEXTE}. */

static int
SizeSpec(
    Tcl_Interp *interp,
    TclType *tp,
    Tcl_Size fixed,
    int depth,
    Tcl_Obj *vis,
    Tcl_Obj **specPtr)
{
    Tcl_Obj *spec, *sub;

    if (tp->binDyn == NULL) {
	*specPtr = Tcl_NewWideIntObj(fixed);
	return TCL_OK;
    }
    spec = Tcl_NewListObj(0, NULL);
    if (tp->binDyn->kind == TCLDYN_PREFIX) {
	if (TclTypeBinRepr(interp, tp->binDyn->pre, depth + 1, vis, &sub) != TCL_OK
		|| sub == NULL) {
	    Tcl_DecrRefCount(spec);
	    return TCL_ERROR;
	}
	Tcl_ListObjAppendElement(NULL, spec, Tcl_NewStringObj("prefix", -1));
	Tcl_ListObjAppendElement(NULL, spec, sub);
    } else {
	if (TclTypeCheckRefs(interp, tp->name, tp->binDyn->expr, vis) != TCL_OK) {
	    Tcl_DecrRefCount(spec);
	    return TCL_ERROR;
	}
	Tcl_ListObjAppendElement(NULL, spec, Tcl_NewStringObj("expr", -1));
	Tcl_ListObjAppendElement(NULL, spec,
		Tcl_NewStringObj(tp->binDyn->expr, -1));
    }
    *specPtr = spec;
    return TCL_OK;
}

int
TclTypeBinReprBody(
    Tcl_Interp *interp,
    TclType *tp,
    int depth,
    Tcl_Obj *vis,
    Tcl_Obj **objPtr)
{
    static const char *const endName[] = {"auto", "le", "be"};
    Tcl_Obj *r = NULL, *sub, *spec;
    Tcl_Size i, len;

    *objPtr = NULL;
    switch (tp->binKind) {
    case TCLBIN_UINT: case TCLBIN_SINT: case TCLBIN_FLOAT:
	r = Tcl_NewListObj(0, NULL);
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
		tp->binKind == TCLBIN_UINT ? "uint"
		: tp->binKind == TCLBIN_SINT ? "sint" : "float", -1));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewWideIntObj(tp->binSize));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
		endName[tp->binEnd], -1));
	*objPtr = r;
	return TCL_OK;
    case TCLBIN_BYTES: case TCLBIN_STR:
	if (SizeSpec(interp, tp, tp->binSize, depth, vis, &spec) != TCL_OK) {
	    return TCL_ERROR;
	}
	r = Tcl_NewListObj(0, NULL);
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
		tp->binKind == TCLBIN_BYTES ? "bytes" : "str", -1));
	Tcl_ListObjAppendElement(NULL, r, spec);
	if (tp->binKind == TCLBIN_STR) {
	    Tcl_ListObjAppendElement(NULL, r,
		    Tcl_NewStringObj(tp->binEnc, -1));
	}
	*objPtr = r;
	return TCL_OK;
    case TCLBIN_CSTRING:
	r = Tcl_NewListObj(0, NULL);
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("cstring", -1));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(tp->binEnc, -1));
	*objPtr = r;
	return TCL_OK;
    default:
	break;
    }
    if (tp->kind == TCLT_INT && tp->bitWidth > 0) {
	if (tp->bitWidth % 8 == 0) {
	    r = Tcl_NewListObj(0, NULL);
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("bits", -1));
	    Tcl_ListObjAppendElement(NULL, r,
		    Tcl_NewWideIntObj(tp->bitWidth / 8));
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
		    endName[tp->binEnd], -1));
	    *objPtr = r;
	}
	return TCL_OK;
    }
    switch (tp->kind) {
    case TCLT_SUM:
	if (tp->binTag != NULL) {
	    Tcl_Obj *vs = Tcl_NewListObj(0, NULL);

	    Tcl_DString ref;
	    int rc;

	    Tcl_DStringInit(&ref);
	    if (tp->binTag[0] != '=') {
		Tcl_DStringAppend(&ref, "$", 1);
		Tcl_DStringAppend(&ref, tp->binTag, TCL_AUTO_LENGTH);
	    }
	    rc = TclTypeCheckRefs(interp, tp->name, Tcl_DStringValue(&ref), vis);
	    Tcl_DStringFree(&ref);
	    if (rc != TCL_OK) {
		Tcl_DecrRefCount(vs);
		return TCL_ERROR;
	    }
	    for (i = 0; i < tp->nfields; i++) {
		Tcl_Obj *item = Tcl_NewListObj(0, NULL);

		if (TclTypeBinRepr(interp, tp->fields[i].type, depth + 1, vis, &sub)
			!= TCL_OK) {
		    Tcl_DecrRefCount(item);
		    Tcl_DecrRefCount(vs);
		    return TCL_ERROR;
		}
		if (sub == NULL) {
		    ERR(interp, "BIN", "variant %s of %s has no binary "
			    "representation", Tcl_GetString(tp->fields[i].name),
			    tp->name);
		    Tcl_DecrRefCount(item);
		    Tcl_DecrRefCount(vs);
		    return TCL_ERROR;
		}
		Tcl_ListObjAppendElement(NULL, item, tp->fields[i].name);
		Tcl_ListObjAppendElement(NULL, item, sub);
		Tcl_ListObjAppendElement(NULL, vs, item);
	    }
	    r = Tcl_NewListObj(0, NULL);
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("tagged", -1));
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(tp->binTag, -1));
	    Tcl_ListObjAppendElement(NULL, r, vs);
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(tp->name, -1));
	    *objPtr = r;
	    return TCL_OK;
	}
	/* Somme de littéraux de même longueur (une constante, "MZ") */
	len = -1;
	for (i = 0; i < tp->nfields; i++) {
	    Tcl_Size l;

	    if (tp->fields[i].type != NULL || tp->fields[i].literal == NULL) {
		return TCL_OK;
	    }
	    l = Tcl_GetCharLength(tp->fields[i].literal);
	    if (len >= 0 && l != len) {
		return TCL_OK;
	    }
	    len = l;
	}
	if (len >= 0) {
	    /* len == 0 : le littéral vide {""} occupe 0 octet (« unit ») */

	    r = Tcl_NewListObj(0, NULL);
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("lit", -1));
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewWideIntObj(len));
	    *objPtr = r;
	}
	return TCL_OK;
    case TCLT_LIST:
	if (tp->arity >= 0 || tp->binDyn != NULL) {
	    if (SizeSpec(interp, tp, tp->arity, depth, vis, &spec)
		    != TCL_OK) {
		return TCL_ERROR;
	    }
	    if (TclTypeBinRepr(interp, tp->elem, depth + 1, vis, &sub) != TCL_OK) {
		Tcl_DecrRefCount(spec);
		return TCL_ERROR;
	    }
	    if (sub != NULL) {
		r = Tcl_NewListObj(0, NULL);
		Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("array", -1));
		Tcl_ListObjAppendElement(NULL, r, spec);
		Tcl_ListObjAppendElement(NULL, r, sub);
		*objPtr = r;
	    } else {
		Tcl_DecrRefCount(spec);
	    }
	}
	return TCL_OK;
    case TCLT_PRODUCT: {
	Tcl_Obj *flds = Tcl_NewListObj(0, NULL);
	Tcl_Obj *vis2 = Tcl_DuplicateObj(vis);

	for (i = 0; i < tp->nfields; i++) {
	    Tcl_Obj *fr, *item;
	    const TclTypeField *f = &tp->fields[i];

	    fr = NULL;
	    if (f->type != NULL && f->type->binLink != NULL) {
		/* La cible d'un lien est lue après tous les champs du produit :
		 * elle peut citer ceux qui suivent. */

		Tcl_Obj *visAll = Tcl_DuplicateObj(vis2);
		Tcl_Size j;
		int rc;

		for (j = i + 1; j < tp->nfields; j++) {
		    if (tp->fields[j].name != NULL) {
			Tcl_ListObjAppendElement(NULL, visAll,
				tp->fields[j].name);
		    }
		}
		rc = TclTypeBinRepr(interp, f->type, depth + 1, visAll, &fr);
		Tcl_DecrRefCount(visAll);
		if (rc != TCL_OK) {
		    Tcl_DecrRefCount(flds);
		    Tcl_DecrRefCount(vis2);
		    return TCL_ERROR;
		}
	    } else if (f->type != NULL
		    && TclTypeBinRepr(interp, f->type, depth + 1, vis2, &fr)
		    != TCL_OK) {
		Tcl_DecrRefCount(flds);
		Tcl_DecrRefCount(vis2);
		return TCL_ERROR;
	    }
	    item = Tcl_NewListObj(0, NULL);
	    Tcl_ListObjAppendElement(NULL, item, f->name != NULL ? f->name
		    : Tcl_NewObj());
	    Tcl_ListObjAppendElement(NULL, item,
		    fr != NULL ? fr : Tcl_NewStringObj("none", -1));
	    Tcl_ListObjAppendElement(NULL, item, Tcl_NewIntObj(
		    f->defval != NULL || f->defcmd != NULL));
	    Tcl_ListObjAppendElement(NULL, flds, item);
	    if (f->name != NULL) {
		Tcl_ListObjAppendElement(NULL, vis2, f->name);
	    }
	}
	Tcl_DecrRefCount(vis2);
	r = Tcl_NewListObj(0, NULL);
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("product", -1));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(tp->name, -1));
	Tcl_ListObjAppendElement(NULL, r, flds);
	*objPtr = r;
	return TCL_OK;
    }
    default:
	return TCL_OK;
    }
}

int
TclTypeBinRepr(
    Tcl_Interp *interp,
    TclType *tp,
    int depth,
    Tcl_Obj *vis,
    Tcl_Obj **objPtr)
{
    Tcl_Obj *inner, *r;

    *objPtr = NULL;
    if (depth > 32) {
	ERR(interp, "BIN", "type %s is too deeply nested (or recursive) for "
		"a binary layout", tp->name);
	return TCL_ERROR;
    }
    if (tp->binLink != NULL) {
	return TclTypeLinkRepr(interp, tp, depth, vis, objPtr);
    }
    if (TclTypeBinReprBody(interp, tp, depth, vis, &inner) != TCL_OK) {
	return TCL_ERROR;
    }
    if (tp->binAt != NULL && inner != NULL) {
	if (TclTypeCheckRefs(interp, tp->name, tp->binAt, vis) != TCL_OK) {
	    Tcl_DecrRefCount(inner);
	    return TCL_ERROR;
	}
	r = Tcl_NewListObj(0, NULL);
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("at", -1));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(tp->binAt, -1));
	Tcl_ListObjAppendElement(NULL, r, inner);
	inner = r;
    }
    *objPtr = inner;
    return TCL_OK;
}

/*
 * type binary : la représentation binaire d'un type, et la porte d'entrée de
 * la couche Tcl (layout/filebinary.tcl) qui lit et écrit des octets.
 *
 *   type binary T                     la représentation de T (forme nue)
 *   type binary {what?}T              idem
 *   type binary {sizeof?}T ?opts?     la taille en octets de T
 *   type binary {is?}T DATA ?opts?    DATA est-elle valide pour T ? (0 ou 1)
 *   type binary decode|encode|deref|space ...
 *
 * Les interrogations sont des annotations LOCALES (voir CONCEPTION-
 * annotations.md) : un texte terminé par "?" n'est jamais un nom de type, donc
 * jamais un cast. Elles s'adressent à cette commande seule, qui lit
 * l'annotation brute de son argument. Une annotation inconnue qui se termine
 * par "?" est une erreur (faute de frappe probable) ; toute autre est ignorée.
 * Les verbes d'action passent à la couche Tcl (::fb::filebinary), qui doit
 * être chargée.
 */

static const char *const binVerbs[] = {
    "decode", "encode", "deref", "space", NULL
};

static int
BinCallFb(Tcl_Interp *interp, const char *cmd, Tcl_Obj *typeObj,
	Tcl_Size nrest, Tcl_Obj *const *rest, const char *verb)
{
    Tcl_Obj **argv;
    Tcl_Size n = 0, i;
    int rc;

    if (Tcl_FindCommand(interp, cmd, NULL, 0) == NULL) {
	ERR(interp, "BIN", "type binary: the binary layer is not loaded "
		"(source layout/filebinary.tcl)");
	return TCL_ERROR;
    }
    argv = (Tcl_Obj **) Tcl_Alloc((size_t) (nrest + 3) * sizeof(Tcl_Obj *));
    argv[n++] = Tcl_NewStringObj(cmd, -1);
    if (verb != NULL) {
	argv[n++] = Tcl_NewStringObj(verb, -1);
    }
    if (typeObj != NULL) {
	argv[n++] = typeObj;
    }
    for (i = 0; i < nrest; i++) {
	argv[n++] = rest[i];
    }
    for (i = 0; i < n; i++) {
	Tcl_IncrRefCount(argv[i]);
    }
    rc = Tcl_EvalObjv(interp, n, argv, 0);
    for (i = 0; i < n; i++) {
	Tcl_DecrRefCount(argv[i]);
    }
    Tcl_Free(argv);
    return rc;
}

/* --------------------------------------------------------------------
 * Codec C de « type binary encode / decode »
 * --------------------------------------------------------------------
 *
 * Entiers u/s de 1, 2, 4 ou 8 octets, flottants de 4 ou 8 octets, produits,
 * listes de taille fixe (list(N).T), chaînes fixes et à zéro final, sommes
 * de littéraux et balisées (v16a) ; tailles et nombres dynamiques : préfixe
 * (string(utf-8,int(u,16,be)), list(int(u,8)).T) ou expression entière sur
 * les champs déjà lus ($len, $len - 4, ($a + $b) * 2) ; at(EXPR).T ; liens
 * *(ORIGINE,REPR).T (origines //, ., ./, ../, cibles quelconques, opt(T))
 * (v16d). Même disposition que la couche Tcl (layout/filebinary.tcl) :
 * remplissage avant chaque champ jusqu'à son alignement, et à la fin d'un
 * produit jusqu'au sien ; alignement d'un scalaire = la plus grande
 * puissance de 2 <= sa taille, plafonnée par -align. Le reste (bitarray,
 * référentiels nommés, -linkdepth fini, -dedupe, lien nul d'un champ à
 * défaut, $h(off) dans une expression, valeur non typée, toute erreur)
 * rend TCL_CONTINUE : la couche Tcl s'en charge, avec ses messages.
 * La variable globale tcl_typebinaryc = 0 désactive le codec (comparaisons).
 */

typedef struct {
    unsigned char *p;
    size_t len, cap;
} BinBuf;

static void
BinBufPut(BinBuf *b, const void *src, size_t n)
{
    if (b->len + n > b->cap) {
	size_t nc = b->cap ? b->cap : 256;

	while (nc < b->len + n) {
	    nc *= 2;
	}
	b->p = (unsigned char *) Tcl_Realloc(b->p, nc);
	b->cap = nc;
    }
    if (src != NULL) {
	memcpy(b->p + b->len, src, n);
    } else {
	memset(b->p + b->len, 0, n);
    }
    b->len += n;
}

static void
BinBufPad(BinBuf *b, size_t al)
{
    if (al > 1 && b->len % al != 0) {
	BinBufPut(b, NULL, al - b->len % al);
    }
}

/* Le contenu d'une valeur, sous toutes ses couches d'annotation. */
static Tcl_Obj *
BinContent(Tcl_Obj *v)
{
    int depth;

    for (depth = 0; TCL_ANNOT_P(v) && depth < 16; depth++) {
	v = TCL_ANNOT_CONTENT(v);
    }
    return v;
}

static int
BinFastScalar(const TclType *tp)
{
    if (tp->bitWidth > 0 || tp->binDyn != NULL || tp->binAt != NULL
	    || tp->binLink != NULL || tp->binTag != NULL) {
	return 0;
    }
    if ((tp->binKind == TCLBIN_UINT || tp->binKind == TCLBIN_SINT)
	    && (tp->binSize == 1 || tp->binSize == 2 || tp->binSize == 4
	    || tp->binSize == 8)) {
	return 1;
    }
    return tp->binKind == TCLBIN_FLOAT && (tp->binSize == 4
	    || tp->binSize == 8);
}

/*
 * Chaînes couvertes par le codec C : octets ou texte de taille fixe
 * (string(raw,8), string(utf-8,16)), texte terminé par un zéro (cstring),
 * et taille dynamique couverte (BinDynCovered : préfixe, expression).
 */
static int BinDynCovered(const TclBinDyn *dyn);

static int BinExprCovered(const char *text);

static int
BinFastString(const TclType *tp)
{
    if (tp->binAt != NULL || tp->binLink != NULL || tp->binTag != NULL
	    || tp->bitWidth > 0) {
	return 0;
    }
    if ((tp->binKind == TCLBIN_BYTES || tp->binKind == TCLBIN_STR)
	    && (tp->binDyn == NULL ? tp->binSize >= 0
		: BinDynCovered(tp->binDyn))
	    && (tp->binKind == TCLBIN_BYTES || tp->binEnc != NULL)) {
	return 1;
    }
    return tp->binKind == TCLBIN_CSTRING && tp->binEnc != NULL;
}

/* Somme de littéraux de même longueur ("MZ", "PE\0\0") : longueur, ou -1. */
static Tcl_Size
BinFastLit(const TclType *tp)
{
    Tcl_Size i, len = -1, l;

    if (tp->kind != TCLT_SUM || tp->binTag != NULL || tp->nfields < 1
	    || tp->binAt != NULL || tp->binLink != NULL) {
	return -1;
    }
    for (i = 0; i < tp->nfields; i++) {
	if (tp->fields[i].type != NULL || tp->fields[i].literal == NULL) {
	    return -1;
	}
	l = Tcl_GetCharLength(tp->fields[i].literal);
	if (len >= 0 && l != len) {
	    return -1;
	}
	len = l;
    }
    return len;
}

/* Largeur du zéro final d'un cstring : 2 pour utf-16 et ucs-2. */
static int
BinNulWidth(const char *enc)
{
    return (enc != NULL && (strncmp(enc, "utf-16", 6) == 0
	    || strncmp(enc, "ucs-2", 5) == 0)) ? 2 : 1;
}

/* Variante d'une somme balisée nommée par le texte tv (comme tagEq). */
static int
BinTagMatch(const TclType *sum, const char *tv)
{
    Tcl_Obj *t = Tcl_NewStringObj(tv, -1);
    Tcl_WideInt wt, wv;
    int tIsInt, v, r = -1;

    Tcl_IncrRefCount(t);
    tIsInt = (Tcl_GetWideIntFromObj(NULL, t, &wt) == TCL_OK);
    for (v = 0; v < (int) sum->nfields && r < 0; v++) {
	Tcl_Obj *name = sum->fields[v].name;

	if (name == NULL) {
	    continue;
	}
	if (strcmp(Tcl_GetString(name), tv) == 0
		|| (tIsInt && Tcl_GetWideIntFromObj(NULL, name, &wv) == TCL_OK
		&& wv == wt)) {
	    r = v;
	}
    }
    Tcl_DecrRefCount(t);
    return r;
}

/* La variante choisie par la balise : champ déjà lu ou écrit du produit
 * englobant (vals[0..nvals-1]), ou constante =texte ; -1 sinon. */
static int
BinTagVariant(const TclType *sum, const TclType *encl, Tcl_Obj **vals,
	Tcl_Size nvals)
{
    if (sum->binTag[0] == '=') {
	return BinTagMatch(sum, sum->binTag + 1);
    }
    if (encl == NULL) {
	return -1;
    }
    return TclTypeTagVariantFrom(encl, nvals, vals, nvals);
}

/* Contexte d'un encodage : options et mémo des alignements par type. */
#define BIN_MEMO 16
typedef struct {
    size_t off;
    BinBuf buf;
} BinLate;

typedef struct {
    size_t cap;
    int bigDefault, hostBig, nmemo;
    BinBuf *out;
    const TclType *memoT[BIN_MEMO];
    size_t memoA[BIN_MEMO];
    BinLate *late;		/* at(...) : posées à la fin, dans l'ordre */
    int nlate, maxlate;
    size_t wbase;		/* position de out dans la sortie (at(...)) */
    size_t *starts;		/* débuts des structures englobantes */
    int nstarts, maxstarts;
    struct BinPend *pend;	/* liens : cibles à écrire après la valeur */
    int npend, maxpend;
} BinCtx;

/* Une cible de lien en attente (encodage) : écrite après la valeur, puis
 * son adresse reportée à patch (comme flushLinks de la couche Tcl). */
typedef struct BinPend {
    size_t patch, origin;
    const TclType *repr, *target;
    Tcl_Obj *payload;		/* référence tenue */
    const TclType *encl;	/* produit dont les champs sont la portée */
    Tcl_Obj *scope;		/* ses champs (liste), référence tenue, ou NULL */
    int fin;
} BinPend;

static void
BinStartPush(size_t **sp, int *n, int *max, size_t pos)
{
    if (*n == *max) {
	*max = *max ? 2 * *max : 8;
	*sp = (size_t *) Tcl_Realloc(*sp, *max * sizeof(size_t));
    }
    (*sp)[(*n)++] = pos;
}

static void
BinPendFree(BinCtx *c, int from)
{
    int k;

    for (k = from; k < c->npend; k++) {
	Tcl_DecrRefCount(c->pend[k].payload);
	if (c->pend[k].scope != NULL) {
	    Tcl_DecrRefCount(c->pend[k].scope);
	}
    }
    c->npend = from;
}

/*
 * Liens *(ORIGINE,REPR).T dans le codec C : origines //, ., ./, ../, ../../
 * (pas les référentiels nommés), adresse entière de 1, 2, 4 ou 8 octets,
 * cible quelconque couverte, opt(T) ({T}some, {unit}none). Pas de
 * -linkdepth fini, ni de -dedupe, ni de lien de frontière, ni de lien nul
 * hors opt (champ à défaut) : la couche Tcl.
 */
static int
BinOriginPos(const char *origin, const size_t *starts, int nstarts,
	size_t here, size_t top, size_t *posPtr)
{
    size_t len = strlen(origin), k;
    int i;

    if (strcmp(origin, "//") == 0) {
	*posPtr = top;
	return 1;
    }
    if (strcmp(origin, ".") == 0) {
	*posPtr = here;
	return 1;
    }
    if (strcmp(origin, "./") == 0) {
	*posPtr = nstarts ? starts[nstarts - 1] : top;
	return 1;
    }
    if (len == 0 || len % 3 != 0) {
	return 0;
    }
    for (k = 0; k < len; k += 3) {
	if (strncmp(origin + k, "../", 3) != 0) {
	    return 0;			/* un référentiel nommé : couche Tcl */
	}
    }
    i = nstarts - 1 - (int) (len / 3);
    if (i < 0) {
	return 0;			/* le message : couche Tcl */
    }
    *posPtr = starts[i];
    return 1;
}

static int
BinOriginCovered(const char *origin)
{
    size_t len = strlen(origin), k;

    if (strcmp(origin, "//") == 0 || strcmp(origin, ".") == 0
	    || strcmp(origin, "./") == 0) {
	return 1;
    }
    if (len == 0 || len % 3 != 0) {
	return 0;
    }
    for (k = 0; k < len; k += 3) {
	if (strncmp(origin + k, "../", 3) != 0) {
	    return 0;
	}
    }
    return 1;
}

/* Lien vers opt(T) : le type T de {T}some (et les indices des variantes),
 * ou NULL (comme LinkReprBody). */
static const TclType *
BinLinkSome(const TclType *tp, int *someIdx, int *noneIdx)
{
    const TclType *t = tp->binLink->target, *some = NULL;
    Tcl_Size i;
    int hasNone = 0;

    if (t->kind != TCLT_SUM || t->binTag != NULL || t->binLink != NULL
	    || t->nfields != 2) {
	return NULL;
    }
    for (i = 0; i < t->nfields; i++) {
	const char *nm = t->fields[i].name ? Tcl_GetString(t->fields[i].name)
		: t->fields[i].literal ? Tcl_GetString(t->fields[i].literal)
		: "";			/* v16w : "none" est un littéral */

	if (strcmp(nm, "some") == 0) {
	    some = t->fields[i].type;
	    if (someIdx) {
		*someIdx = (int) i;
	    }
	} else if (strcmp(nm, "none") == 0) {
	    hasNone = 1;
	    if (noneIdx) {
		*noneIdx = (int) i;
	    }
	}
    }
    return hasNone ? some : NULL;
}

/* La valeur nulle d'un lien (texte), ou NULL s'il n'en a pas. */
static const char *
BinLinkNull(const TclType *tp)
{
    if (tp->binLink->nullVal != NULL) {
	return tp->binLink->nullVal;
    }
    return BinLinkSome(tp, NULL, NULL) != NULL ? "0" : NULL;
}

static size_t BinFastAlign(const TclType *tp, size_t cap, int depth);

static size_t
BinAlignOf(BinCtx *c, const TclType *tp, int depth)
{
    int k;
    size_t a;

    for (k = 0; k < c->nmemo; k++) {
	if (c->memoT[k] == tp) {
	    return c->memoA[k];
	}
    }
    a = BinFastAlign(tp, c->cap, depth);
    if (c->nmemo < BIN_MEMO) {
	c->memoT[c->nmemo] = tp;
	c->memoA[c->nmemo++] = a;
    }
    return a;
}

/* Les cibles des liens atteignables depuis tp sont-elles couvertes ?
 * (BinFastAlign ne suit pas les liens : une liste chaînée est récursive) */
static int
BinLinksCovered(const TclType *tp, size_t cap, const TclType **seen,
	int *nseen, int depth)
{
    Tcl_Size i;
    int k;

    if (tp == NULL || depth > 64) {
	return 0;
    }
    for (k = 0; k < *nseen; k++) {
	if (seen[k] == tp) {
	    return 1;
	}
    }
    if (*nseen >= 64) {
	return 0;
    }
    seen[(*nseen)++] = tp;
    if (tp->binLink != NULL) {
	const TclType *t = BinLinkSome(tp, NULL, NULL);

	if (t == NULL) {
	    t = tp->binLink->target;
	}
	return BinFastAlign(t, cap, 0) != 0
		&& BinLinksCovered(t, cap, seen, nseen, depth + 1);
    }
    if (tp->binAt != NULL) {
	return BinLinksCovered(tp->binAtBody, cap, seen, nseen, depth + 1);
    }
    if (tp->kind == TCLT_LIST && tp->elem != NULL) {
	return BinLinksCovered(tp->elem, cap, seen, nseen, depth + 1);
    }
    if (tp->kind == TCLT_PRODUCT || (tp->kind == TCLT_SUM
	    && tp->binTag != NULL)) {
	for (i = 0; i < tp->nfields; i++) {
	    if (tp->fields[i].type != NULL && !BinLinksCovered(
		    tp->fields[i].type, cap, seen, nseen, depth + 1)) {
		return 0;
	    }
	}
    }
    return 1;
}

/* Alignement d'un type couvert ; 0 si le type n'est pas couvert. */
static size_t
BinFastAlign(const TclType *tp, size_t cap, int depth)
{
    Tcl_Size i;
    size_t m = 1, a;

    if (depth > 32) {
	return 0;
    }
    if (tp->binLink != NULL) {
	/* *(ORIGINE,REPR).T : l'adresse ici (la cible : BinLinksCovered) */
	if (tp->binAt != NULL || !BinOriginCovered(tp->binLink->origin)
		|| !BinFastScalar(tp->binLink->repr)) {
	    return 0;
	}
	return BinFastAlign(tp->binLink->repr, cap, depth + 1);
    }
    if (tp->binAt != NULL) {
	/* at(EXPR).T : ailleurs ; alignement 1 ici, comme la couche Tcl */
	return (tp->binAtBody != NULL && tp->binLink == NULL
		&& BinExprCovered(tp->binAt)
		&& BinFastAlign(tp->binAtBody, cap, depth + 1) != 0) ? 1 : 0;
    }
    if (BinFastScalar(tp)) {
	size_t p = 1;

	while (p * 2 <= (size_t) tp->binSize) {
	    p *= 2;
	}
	return (cap <= 1) ? 1 : (p < cap ? p : cap);
    }
    if (BinFastString(tp) || BinFastLit(tp) >= 0) {
	return 1;			/* octets : pas d'alignement */
    }
    if (tp->kind == TCLT_SUM && tp->binTag != NULL && tp->binAt == NULL
	    && tp->binLink == NULL && tp->nfields > 0) {
	for (i = 0; i < tp->nfields; i++) {
	    if (tp->fields[i].type == NULL
		    || BinFastAlign(tp->fields[i].type, cap, depth + 1) == 0) {
		return 0;
	    }
	}
	return 1;			/* comme la couche Tcl (alignOf tagged) */
    }
    if (tp->binAt != NULL || tp->binLink != NULL || tp->binTag != NULL) {
	return 0;
    }
    if (tp->kind == TCLT_LIST && tp->elem != NULL) {
	if (tp->binDyn != NULL && !BinDynCovered(tp->binDyn)) {
	    return 0;
	}
	if (tp->binDyn == NULL && tp->arity < 0) {
	    return 0;			/* liste sans taille : pas binaire */
	}
	return BinFastAlign(tp->elem, cap, depth + 1);
    }
    if (tp->kind == TCLT_PRODUCT && tp->nfields > 0) {
	for (i = 0; i < tp->nfields; i++) {
	    if (tp->fields[i].type == NULL) {
		return 0;
	    }
	    a = BinFastAlign(tp->fields[i].type, cap, depth + 1);
	    if (a == 0) {
		return 0;
	    }
	    if (a > m) {
		m = a;
	    }
	}
	return (cap <= 1) ? 1 : m;
    }
    return 0;
}

/*
 * Cases d'une liste compacte et octets du codec : quand un élément a, sous
 * les options de l'appel (-align, -endian), exactement la disposition de sa
 * case (mêmes scalaires aux mêmes décalages, même taille, boutisme de la
 * machine), une liste en cases s'encode et se décode par copie de ses
 * scalaires, sans objet par élément. Le remplissage reste à zéro.
 */
#define BIN_FLAT_MAX 64

static size_t
BinAlignUp(size_t x, size_t a)
{
    return (a > 1) ? (x + a - 1) / a * a : x;
}

/* Disposition binaire d'un élément, à plat ; nombre de scalaires ou -1. */
static int
BinFlat(BinCtx *c, const TclType *tp, size_t *pos, int depth, int k,
	size_t off[], int size[], int isFloat[])
{
    Tcl_Size i;

    if (depth > 32 || tp->binLink != NULL || tp->binAt != NULL) {
	return -1;			/* un lien, at(...) : pas une case */
    }
    if (BinFastScalar(tp)) {
	int big = tp->binEnd == TCLBIN_BE
		|| (tp->binEnd == TCLBIN_AUTO && c->bigDefault);

	if (big != c->hostBig || k >= BIN_FLAT_MAX) {
	    return -1;
	}
	off[k] = *pos;
	size[k] = (int) tp->binSize;
	isFloat[k] = (tp->binKind == TCLBIN_FLOAT);
	*pos += (size_t) tp->binSize;
	return k + 1;
    }
    if (tp->kind != TCLT_PRODUCT || tp->nfields < 1) {
	return -1;
    }
    for (i = 0; i < tp->nfields; i++) {
	const TclType *ft = tp->fields[i].type;

	if (ft == NULL) {
	    return -1;
	}
	*pos = BinAlignUp(*pos, BinAlignOf(c, ft, depth + 1));
	k = BinFlat(c, ft, pos, depth + 1, k, off, size, isFloat);
	if (k < 0) {
	    return -1;
	}
    }
    *pos = BinAlignUp(*pos, BinAlignOf(c, tp, depth));
    return k;
}

/* Nombre de scalaires (off, size remplis) si les cases de et ont la
 * disposition binaire ; -1 sinon. */
static int
BinCellsMatch(BinCtx *c, const TclType *et, size_t *stridePtr, size_t off[],
	int size[])
{
    size_t coff[BIN_FLAT_MAX], stride, pos = 0;
    int csize[BIN_FLAT_MAX], cfl[BIN_FLAT_MAX], fl[BIN_FLAT_MAX], nc, nb, i;

    nc = TclCompactFlat((TclType *) et, &stride, BIN_FLAT_MAX, coff, csize,
	    cfl);
    if (nc <= 0) {
	return -1;
    }
    nb = BinFlat(c, et, &pos, 1, 0, off, size, fl);
    if (nb != nc || pos != stride) {
	return -1;
    }
    for (i = 0; i < nc; i++) {
	if (off[i] != coff[i] || size[i] != csize[i] || fl[i] != cfl[i]) {
	    return -1;
	}
    }
    *stridePtr = stride;
    return nc;
}

/* Copie les scalaires de n cases (le remplissage de dst reste tel quel). */
static void
BinCopyCells(unsigned char *dst, const unsigned char *src, Tcl_Size n,
	size_t stride, int ns, const size_t off[], const int size[])
{
    Tcl_Size i;
    int k;
    size_t sum = 0;

    for (k = 0; k < ns; k++) {
	sum += (size_t) size[k];
    }
    if (sum == stride) {
	memcpy(dst, src, (size_t) n * stride);	/* sans remplissage : un bloc */
	return;
    }
    for (i = 0; i < n; i++) {
	size_t base = (size_t) i * stride;

	for (k = 0; k < ns; k++) {
	    memcpy(dst + base + off[k], src + base + off[k], (size_t) size[k]);
	}
    }
}

/*
 * Tailles et nombres dynamiques (TclBinDyn) dans le codec C.
 *
 * Expression : le sous-ensemble entier d'expr que la couche Tcl évalue le
 * plus souvent, sur les champs déjà lus ou écrits du produit englobant :
 * $champ, entiers, + - * / % (division et reste au plancher, comme expr),
 * moins unaire, parenthèses. Tout le reste ($h(off), champ d'un produit
 * extérieur, nombre non entier, division par zéro, taille négative) rend
 * TCL_CONTINUE : la couche Tcl, avec ses messages.
 */
typedef struct {
    const char *p;
    const TclType *encl;
    Tcl_Obj **vals;
    Tcl_Size nvals;
    int bad;
} BinExprCtx;

static Tcl_WideInt BinExprSum(BinExprCtx *e);

static void
BinExprSkip(BinExprCtx *e)
{
    while (*e->p == ' ' || *e->p == '\t') {
	e->p++;
    }
}

static Tcl_WideInt
BinExprAtom(BinExprCtx *e)
{
    Tcl_WideInt v = 0;

    BinExprSkip(e);
    if (*e->p == '-') {
	e->p++;
	return -BinExprAtom(e);
    }
    if (*e->p == '+') {
	e->p++;
	return BinExprAtom(e);
    }
    if (*e->p == '(') {
	e->p++;
	v = BinExprSum(e);
	BinExprSkip(e);
	if (*e->p != ')') {
	    e->bad = 1;
	    return 0;
	}
	e->p++;
	return v;
    }
    if (*e->p >= '0' && *e->p <= '9') {
	if (e->p[0] == '0' && e->p[1] != '\0' && strchr("xXbBoO", e->p[1])) {
	    e->bad = 1;			/* 0x10... : la couche Tcl */
	    return 0;
	}
	while (*e->p >= '0' && *e->p <= '9') {
	    if (v > (WIDE_MAX - 9) / 10) {
		e->bad = 1;
		return 0;
	    }
	    v = v * 10 + (*e->p++ - '0');
	}
	return v;
    }
    if (*e->p == '$') {
	const char *q = ++e->p;
	Tcl_Size f, len;

	while (isalnum(UCHAR(*e->p)) || *e->p == '_') {
	    e->p++;
	}
	len = e->p - q;
	if (len == 0 || *e->p == '(' || *e->p == ':' || e->encl == NULL) {
	    e->bad = 1;			/* $h(off), ${x}, ::x : la couche Tcl */
	    return 0;
	}
	for (f = 0; f < e->nvals; f++) {
	    const char *fn = (e->encl->fields[f].name != NULL)
		    ? Tcl_GetString(e->encl->fields[f].name) : NULL;

	    if (fn != NULL && (Tcl_Size) strlen(fn) == len
		    && strncmp(fn, q, (size_t) len) == 0) {
		break;
	    }
	}
	if (f == e->nvals || Tcl_GetWideIntFromObj(NULL,
		BinContent(e->vals[f]), &v) != TCL_OK) {
	    e->bad = 1;
	    return 0;
	}
	return v;
    }
    e->bad = 1;
    return 0;
}

static Tcl_WideInt
BinExprProd(BinExprCtx *e)
{
    Tcl_WideInt v = BinExprAtom(e), w, q;

    for (;;) {
	char op;

	BinExprSkip(e);
	op = *e->p;
	if (e->bad || (op != '*' && op != '/' && op != '%') || e->p[1] == '*') {
	    return v;			/* ** : la couche Tcl */
	}
	e->p++;
	w = BinExprAtom(e);
	if (e->bad) {
	    return 0;
	}
	if (op == '*') {
	    v *= w;
	} else if (w == 0) {
	    e->bad = 1;
	    return 0;
	} else {
	    /* division et reste au plancher, comme expr */
	    q = v / w;
	    if ((v % w != 0) && ((v < 0) != (w < 0))) {
		q--;
	    }
	    v = (op == '/') ? q : v - q * w;
	}
    }
}

static Tcl_WideInt
BinExprSum(BinExprCtx *e)
{
    Tcl_WideInt v = BinExprProd(e), w;

    for (;;) {
	char op;

	BinExprSkip(e);
	op = *e->p;
	if (e->bad || (op != '+' && op != '-')) {
	    return v;
	}
	e->p++;
	w = BinExprProd(e);
	v = (op == '+') ? v + w : v - w;
    }
}

/* L'expression est-elle de la forme couverte ? (syntaxe seulement) */
static int
BinExprCovered(const char *text)
{
    const char *p;

    for (p = text; *p != '\0'; p++) {
	if (strchr("0123456789+-*/%() \t$_", *p) == NULL && !isalnum(UCHAR(*p))) {
	    return 0;
	}
	if (*p == '$' && (p[1] == '{' || !(isalpha(UCHAR(p[1])) || p[1] == '_'))) {
	    return 0;
	}
	if (*p == '*' && p[1] == '*') {
	    return 0;
	}
    }
    return 1;
}

/* Une taille dynamique couverte : préfixe entier 1, 2, 4 ou 8 octets, ou
 * expression de la forme couverte. */
static int
BinDynCovered(const TclBinDyn *dyn)
{
    if (dyn->kind == TCLDYN_PREFIX) {
	return dyn->pre != NULL && BinFastScalar(dyn->pre)
		&& dyn->pre->binKind == TCLBIN_UINT;
    }
    return dyn->kind == TCLDYN_EXPR && dyn->expr != NULL
	    && BinExprCovered(dyn->expr);
}

/* La valeur d'une expression de taille ou de position : TCL_OK, ou
 * TCL_CONTINUE. */
static int
BinExprValue(const char *text, const TclType *encl, Tcl_Obj **vals,
	Tcl_Size nvals, Tcl_WideInt *wantPtr)
{
    BinExprCtx e;
    Tcl_WideInt v;

    e.p = text;
    e.encl = encl;
    e.vals = vals;
    e.nvals = nvals;
    e.bad = 0;
    v = BinExprSum(&e);
    BinExprSkip(&e);
    if (e.bad || *e.p != '\0' || v < 0) {
	return TCL_CONTINUE;
    }
    *wantPtr = v;
    return TCL_OK;
}

static int
BinDynExpr(const TclBinDyn *dyn, const TclType *encl, Tcl_Obj **vals,
	Tcl_Size nvals, Tcl_WideInt *wantPtr)
{
    return BinExprValue(dyn->expr, encl, vals, nvals, wantPtr);
}

static int BinFastEnc(BinCtx *c, const TclType *tp, Tcl_Obj *v,
	const TclType *encl, Tcl_Obj **vals, Tcl_Size nvals, int depth);
static int BinFlushLinks(BinCtx *c);

/* Écriture : n éléments ou octets. Préfixe : écrit (tronqué comme binary
 * format) ; expression : doit valoir n. */
static int
BinDynWrite(BinCtx *c, const TclBinDyn *dyn, Tcl_Size n, const TclType *encl,
	Tcl_Obj **vals, Tcl_Size nvals)
{
    Tcl_WideInt want;
    Tcl_Obj *o;
    int rc;

    if (dyn->kind == TCLDYN_PREFIX) {
	o = Tcl_NewWideIntObj((Tcl_WideInt) n);
	Tcl_IncrRefCount(o);
	rc = BinFastEnc(c, dyn->pre, o, NULL, NULL, 0, 1);
	Tcl_DecrRefCount(o);
	return rc;
    }
    if (BinDynExpr(dyn, encl, vals, nvals, &want) != TCL_OK
	    || want != (Tcl_WideInt) n) {
	return TCL_CONTINUE;		/* le message : couche Tcl */
    }
    return TCL_OK;
}

static int
BinFastEnc(BinCtx *c, const TclType *tp, Tcl_Obj *v, const TclType *encl,
	Tcl_Obj **vals, Tcl_Size nvals, int depth)
{
    BinBuf *out = c->out;
    int bigDefault = c->bigDefault, hostBig = c->hostBig;
    Tcl_Obj **elv, *orig = v;
    Tcl_Size n, i;

    v = BinContent(v);
    if (tp->binLink != NULL) {
	/* *(ORIGINE,REPR).T : l'adresse 0 ici, la cible après la valeur
	 * (BinFlushLinks), son adresse reportée ensuite */
	const TclBinLink *lk = tp->binLink;
	const TclType *target = lk->target, *some;
	Tcl_Obj *payload = orig, *zero;
	TclType *ot = NULL;
	size_t origin;
	int someIdx = -1, noneIdx = -1, var = -1, rc;

	if (lk->ref != NULL && TclAnnotInfo(orig, NULL, &ot, NULL, NULL) == 1
		&& ot == lk->ref) {
	    return TCL_CONTINUE;	/* lien de frontière : couche Tcl */
	}
	some = BinLinkSome(tp, &someIdx, &noneIdx);
	if (some != NULL) {
	    Tcl_Obj *content = NULL;

	    if (TclAnnotInfo(orig, &content, &ot, &var, NULL) != 1) {
		/* champ d'un produit : contenu nu, la variante se déduit
		 * (comme la lecture $x(champ) de la couche Tcl) */
		Tcl_Size ln = 1;

		ot = lk->target;
		content = v;
		var = -1;
		if (Tcl_ListObjLength(NULL, content, &ln) != TCL_OK) {
		    return TCL_CONTINUE;
		}
		if (ln > 0) {
		    var = someIdx;	/* none est "" : un contenu non vide est
					 * some (sa forme : à l'encodage) ; pas de
					 * validation de toute la suite */
		} else if (TclTypeValidate(NULL, ot, content, -1, &var)
			!= TCL_OK) {
		    return TCL_CONTINUE;
		}
	    }
	    if (ot != NULL && TclSumTagged(ot)) {
		/* v16w : "some charge" ou "none" */
		Tcl_Obj *pl = NULL;

		var = TclSumDecode(ot, content, &pl);
		content = pl;
	    }
	    if (ot == NULL || ot->kind != TCLT_SUM || var < 0
		    || var >= (int) ot->nfields) {
		return TCL_CONTINUE;
	    }
	    if (strcmp(Tcl_GetString(ot->fields[var].name != NULL
		    ? ot->fields[var].name : ot->fields[var].literal), "none")
		    == 0) {
		Tcl_WideInt w;
		Tcl_Obj *nt = Tcl_NewStringObj(BinLinkNull(tp), -1);

		Tcl_IncrRefCount(nt);
		rc = Tcl_GetWideIntFromObj(NULL, nt, &w);
		Tcl_DecrRefCount(nt);
		if (rc != TCL_OK) {
		    return TCL_CONTINUE;
		}
		zero = Tcl_NewWideIntObj(w);
		Tcl_IncrRefCount(zero);
		rc = BinFastEnc(c, lk->repr, zero, NULL, NULL, 0, depth + 1);
		Tcl_DecrRefCount(zero);
		return rc;
	    }
	    if (ot->fields[var].name == NULL || content == NULL
		    || strcmp(Tcl_GetString(ot->fields[var].name), "some")
		    != 0) {
		return TCL_CONTINUE;
	    }
	    payload = content;
	    target = some;
	}
	if (!BinOriginPos(lk->origin, c->starts, c->nstarts,
		c->wbase + out->len, 0, &origin)) {
	    return TCL_CONTINUE;
	}
	if (c->npend == c->maxpend) {
	    c->maxpend = c->maxpend ? 2 * c->maxpend : 8;
	    c->pend = (BinPend *) Tcl_Realloc(c->pend,
		    c->maxpend * sizeof(BinPend));
	}
	c->pend[c->npend].patch = out->len;
	c->pend[c->npend].origin = origin;
	c->pend[c->npend].repr = lk->repr;
	c->pend[c->npend].target = target;
	c->pend[c->npend].payload = payload;
	Tcl_IncrRefCount(payload);
	c->pend[c->npend].encl = NULL;
	c->pend[c->npend].scope = NULL;
	c->pend[c->npend].fin = 0;
	c->npend++;
	zero = Tcl_NewWideIntObj(0);
	Tcl_IncrRefCount(zero);
	rc = BinFastEnc(c, lk->repr, zero, NULL, NULL, 0, depth + 1);
	Tcl_DecrRefCount(zero);
	return rc;
    }
    if (tp->binAt != NULL) {
	/* at(EXPR).T : encodé à part, posé à la position EXPR à la fin (le
	 * remplissage y est compté depuis le début de la partie, comme dans
	 * la couche Tcl) */
	Tcl_WideInt off;
	BinBuf sub = {NULL, 0, 0};
	int rc;

	if (tp->binAtBody == NULL || BinExprValue(tp->binAt, encl, vals, nvals,
		&off) != TCL_OK) {
	    return TCL_CONTINUE;
	}
	{
	    /* comme la couche Tcl : wbase = la position, pas de structure
	     * englobante, des liens à part (écrits dans la partie) */
	    size_t sw = c->wbase, *ss = c->starts;
	    int sn = c->nstarts, sm = c->maxstarts, pn = c->npend;
	    int pm = c->maxpend;
	    BinPend *pp = c->pend;

	    c->wbase = (size_t) off;
	    c->starts = NULL;
	    c->nstarts = c->maxstarts = 0;
	    c->pend = NULL;
	    c->npend = c->maxpend = 0;
	    c->out = &sub;
	    rc = BinFastEnc(c, tp->binAtBody, v, encl, vals, nvals, depth + 1);
	    if (rc == TCL_OK) {
		rc = BinFlushLinks(c);
	    }
	    BinPendFree(c, 0);
	    if (c->pend != NULL) {
		Tcl_Free(c->pend);
	    }
	    if (c->starts != NULL) {
		Tcl_Free(c->starts);
	    }
	    c->out = out;
	    c->wbase = sw;
	    c->starts = ss;
	    c->nstarts = sn;
	    c->maxstarts = sm;
	    c->pend = pp;
	    c->npend = pn;
	    c->maxpend = pm;
	}
	if (rc != TCL_OK) {
	    if (sub.p != NULL) {
		Tcl_Free(sub.p);
	    }
	    return rc;
	}
	if (c->nlate == c->maxlate) {
	    c->maxlate = c->maxlate ? 2 * c->maxlate : 8;
	    c->late = (BinLate *) Tcl_Realloc(c->late,
		    c->maxlate * sizeof(BinLate));
	}
	c->late[c->nlate].off = (size_t) off;
	c->late[c->nlate++].buf = sub;
	return TCL_OK;
    }
    if (tp->kind == TCLT_SUM && tp->binTag != NULL) {
	/* somme balisée : la balise (déjà écrite) choisit la variante, qui
	 * doit être celle de la valeur */
	int var = BinTagVariant(tp, encl, vals, nvals), own = -1;
	TclType *ot = NULL;

	if (var < 0 || tp->fields[var].type == NULL) {
	    return TCL_CONTINUE;		/* le message : couche Tcl */
	}
	if (TclAnnotInfo(orig, NULL, &ot, &own, NULL) == 1
		&& (ot != tp || own != var)) {
	    return TCL_CONTINUE;
	}
	return BinFastEnc(c, tp->fields[var].type, v, NULL, NULL, 0,
		depth + 1);
    }
    if (BinFastLit(tp) >= 0) {
	unsigned char *b = Tcl_GetBytesFromObj(NULL, v, &n);

	if (b == NULL) {
	    return TCL_CONTINUE;
	}
	BinBufPut(out, b, (size_t) n);
	return TCL_OK;
    }
    if (BinFastString(tp)) {
	if (tp->binKind == TCLBIN_BYTES) {
	    unsigned char *b = Tcl_GetBytesFromObj(NULL, v, &n);
	    int rc;

	    if (b == NULL) {
		return TCL_CONTINUE;
	    }
	    if (tp->binDyn != NULL) {
		/* string(raw,$len), string(raw,int(u,16)) : la taille d'abord */
		rc = BinDynWrite(c, tp->binDyn, n, encl, vals, nvals);
		if (rc != TCL_OK) {
		    return rc;
		}
		b = Tcl_GetBytesFromObj(NULL, v, &n);	/* v n'a pas changé */
	    }
	    BinBufPut(out, b, (size_t) n);	/* comme la couche Tcl */
	    return TCL_OK;
	} else {
	    Tcl_Encoding enc = Tcl_GetEncoding(NULL, tp->binEnc);
	    Tcl_DString ds;
	    Tcl_Size len;
	    const char *str = Tcl_GetStringFromObj(v, &len);
	    int rc;

	    if (enc == NULL) {
		return TCL_CONTINUE;
	    }
	    Tcl_DStringInit(&ds);
	    rc = Tcl_UtfToExternalDStringEx(NULL, enc, str, len,
		    TCL_ENCODING_PROFILE_STRICT, &ds, NULL);
	    Tcl_FreeEncoding(enc);
	    n = Tcl_DStringLength(&ds);
	    if (rc != TCL_OK || (tp->binKind == TCLBIN_STR
		    && tp->binDyn == NULL && n > tp->binSize)) {
		Tcl_DStringFree(&ds);
		return TCL_CONTINUE;
	    }
	    if (tp->binDyn != NULL) {
		/* string(utf-8,$len), string(utf-8,int(u,16,be)) : la taille
		 * en octets, puis le texte, sans remplissage */
		rc = BinDynWrite(c, tp->binDyn, n, encl, vals, nvals);
		if (rc == TCL_OK) {
		    BinBufPut(out, Tcl_DStringValue(&ds), (size_t) n);
		}
		Tcl_DStringFree(&ds);
		return rc;
	    }
	    BinBufPut(out, Tcl_DStringValue(&ds), (size_t) n);
	    Tcl_DStringFree(&ds);
	    BinBufPut(out, NULL, tp->binKind == TCLBIN_STR
		    ? (size_t) (tp->binSize - n)
		    : (size_t) BinNulWidth(tp->binEnc));
	    return TCL_OK;
	}
    }
    if (BinFastScalar(tp)) {
	unsigned char buf[8], tmp;
	int big = tp->binEnd == TCLBIN_BE
		|| (tp->binEnd == TCLBIN_AUTO && bigDefault);
	size_t sz = (size_t) tp->binSize, k;

	if (tp->binKind == TCLBIN_FLOAT) {
	    double d;

	    if (Tcl_GetDoubleFromObj(NULL, v, &d) != TCL_OK) {
		return TCL_CONTINUE;
	    }
	    if (sz == 4) {
		float f = (float) d;

		memcpy(buf, &f, 4);
	    } else {
		memcpy(buf, &d, 8);
	    }
	    if (big != hostBig) {
		for (k = 0; k < sz / 2; k++) {
		    tmp = buf[k];
		    buf[k] = buf[sz - 1 - k];
		    buf[sz - 1 - k] = tmp;
		}
	    }
	} else {
	    Tcl_WideInt w;
	    unsigned long long u;

	    if (Tcl_GetWideIntFromObj(NULL, v, &w) != TCL_OK) {
		return TCL_CONTINUE;	/* u64 > 2^63, texte... : la couche Tcl */
	    }
	    u = (unsigned long long) w;
	    for (k = 0; k < sz; k++) {	/* octet de poids faible d'abord */
		buf[big ? sz - 1 - k : k] = (unsigned char) (u >> (8 * k));
	    }
	}
	BinBufPut(out, buf, sz);
	return TCL_OK;
    }
    if (tp->kind == TCLT_LIST && tp->elem != NULL) {
	/* une liste en cases à la disposition binaire : copie des scalaires */
	const unsigned char *cells;
	size_t off[BIN_FLAT_MAX], stride;
	int size[BIN_FLAT_MAX], ns;
	Tcl_WideInt want;

	(void) want;
	if ((cells = TclCompactData(v, tp->elem, &n)) != NULL
		&& (ns = BinCellsMatch(c, tp->elem, &stride, off, size)) > 0
		&& (tp->binDyn == NULL || tp->binDyn->kind != TCLDYN_PREFIX
		    || (out->len + (size_t) tp->binDyn->pre->binSize)
			% BinAlignOf(c, tp->elem, depth + 1) == 0)) {
	    /* (après un préfixe, les cases doivent rester alignées) */
	    if (tp->binDyn != NULL) {
		int rc = BinDynWrite(c, tp->binDyn, n, encl, vals, nvals);

		if (rc != TCL_OK) {
		    return rc;
		}
	    } else if (n != tp->arity) {
		return TCL_CONTINUE;
	    }
	    {
		size_t at = out->len;

		BinBufPut(out, NULL, (size_t) n * stride);
		BinCopyCells(out->p + at, cells, n, stride, ns, off, size);
	    }
	    return TCL_OK;
	}
    }
    if (Tcl_ListObjGetElements(NULL, v, &n, &elv) != TCL_OK) {
	return TCL_CONTINUE;
    }
    if (tp->kind == TCLT_LIST) {
	if (tp->binDyn != NULL) {
	    /* list($n).T, list(int(u,8)).T : nombre vérifié, ou préfixe écrit */
	    int rc = BinDynWrite(c, tp->binDyn, n, encl, vals, nvals);

	    if (rc != TCL_OK) {
		return rc;
	    }
	} else if (n != tp->arity) {
	    return TCL_CONTINUE;
	}
	for (i = 0; i < n; i++) {
	    int rc = BinFastEnc(c, tp->elem, elv[i], NULL, NULL, 0, depth + 1);

	    if (rc != TCL_OK) {
		return rc;
	    }
	}
	return TCL_OK;
    }
    /* produit : les champs, dans l'ordre du type */
    if (n != tp->nfields) {
	return TCL_CONTINUE;
    }
    {
	int n0 = c->npend, ns0 = c->nstarts, k;

	for (i = 0; i < n; i++) {
	    const TclType *ft = tp->fields[i].type;
	    int rc;

	    if (ft->binLink != NULL && tp->fields[i].defval != NULL) {
		c->nstarts = ns0;
		return TCL_CONTINUE;	/* lien nul possible : couche Tcl */
	    }
	    BinBufPad(out, BinAlignOf(c, ft, depth + 1));
	    if (i == 0) {
		/* le début de la structure : son premier champ, aligné */
		BinStartPush(&c->starts, &c->nstarts, &c->maxstarts,
			c->wbase + out->len);
	    }
	    rc = BinFastEnc(c, ft, elv[i], tp, elv, i, depth + 1);
	    if (rc != TCL_OK) {
		c->nstarts = ns0;
		return rc;
	    }
	}
	c->nstarts = ns0;
	/* les cibles des liens voient TOUS les champs du produit */
	for (k = n0; k < c->npend; k++) {
	    if (!c->pend[k].fin) {
		c->pend[k].encl = tp;
		c->pend[k].scope = v;
		Tcl_IncrRefCount(v);
		c->pend[k].fin = 1;
	    }
	}
    }
    BinBufPad(out, BinAlignOf(c, tp, depth));
    return TCL_OK;
}

/* Les cibles des liens en attente, à la suite de la sortie (alignées), puis
 * leurs adresses reportées ; une cible peut en ajouter d'autres. */
static int
BinFlushLinks(BinCtx *c)
{
    int k, rc;

    for (k = 0; k < c->npend; k++) {
	BinPend it = c->pend[k];	/* copie : pend peut être agrandi */
	BinBuf *out = c->out, tmp = {NULL, 0, 0};
	Tcl_Obj **sv = NULL, *relObj;
	Tcl_Size sn = 0;
	size_t tpos, *ss = c->starts;
	int sns = c->nstarts, sms = c->maxstarts;
	Tcl_WideInt rel;

	BinBufPad(out, BinAlignOf(c, it.target, 1));
	tpos = c->wbase + out->len;
	if (it.scope != NULL && Tcl_ListObjGetElements(NULL, it.scope, &sn,
		&sv) != TCL_OK) {
	    return TCL_CONTINUE;
	}
	c->starts = NULL;		/* starts {} pour la cible */
	c->nstarts = c->maxstarts = 0;
	rc = BinFastEnc(c, it.target, it.payload, it.encl, sv,
		(it.encl != NULL) ? sn : 0, 1);
	if (c->starts != NULL) {
	    Tcl_Free(c->starts);
	}
	c->starts = ss;
	c->nstarts = sns;
	c->maxstarts = sms;
	if (rc != TCL_OK) {
	    return rc;
	}
	rel = (Tcl_WideInt) tpos - (Tcl_WideInt) it.origin;
	if (rel < 0 && it.repr->binKind == TCLBIN_UINT) {
	    return TCL_CONTINUE;	/* le message : couche Tcl */
	}
	relObj = Tcl_NewWideIntObj(rel);
	Tcl_IncrRefCount(relObj);
	c->out = &tmp;
	rc = BinFastEnc(c, it.repr, relObj, NULL, NULL, 0, 1);
	c->out = out;
	Tcl_DecrRefCount(relObj);
	if (rc == TCL_OK) {
	    memcpy(out->p + it.patch, tmp.p, tmp.len);
	}
	if (tmp.p != NULL) {
	    Tcl_Free(tmp.p);
	}
	if (rc != TCL_OK) {
	    return rc;
	}
    }
    return TCL_OK;
}

/* type binary encode TYPE VALUE ?-endian E? ?-align A? : TCL_OK (résultat
 * posé), TCL_ERROR, ou TCL_CONTINUE (la couche Tcl prend le relais). */
static int
BinEncodeFast(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    const char *flag = Tcl_GetVar2(interp, "tcl_typebinaryc", NULL,
	    TCL_GLOBAL_ONLY);
    TclType *tp, *vt = NULL;
    size_t cap = 1;
    int bigDefault = 0, hostBig, rc;
    union { unsigned short s; unsigned char c[2]; } probe;
    Tcl_Size i, len;
    const char *text;
    BinBuf out = {NULL, 0, 0};
    BinCtx ctx;

    if ((flag != NULL && strcmp(flag, "0") == 0) || objc < 2 || objc % 2) {
	return TCL_CONTINUE;
    }
    for (i = 2; i < objc; i += 2) {
	const char *o = Tcl_GetString(objv[i]), *a = Tcl_GetString(objv[i + 1]);

	if (strcmp(o, "-endian") == 0 && strcmp(a, "little") == 0) {
	    bigDefault = 0;
	} else if (strcmp(o, "-endian") == 0 && strcmp(a, "big") == 0) {
	    bigDefault = 1;
	} else if (strcmp(o, "-align") == 0 && strcmp(a, "packed") == 0) {
	    cap = 1;
	} else if (strcmp(o, "-align") == 0 && strcmp(a, "natural") == 0) {
	    cap = 8;
	} else if (strcmp(o, "-align") == 0) {
	    Tcl_WideInt w;

	    if (Tcl_GetWideIntFromObj(NULL, objv[i + 1], &w) != TCL_OK
		    || w < 1 || (w & (w - 1)) != 0) {
		return TCL_CONTINUE;
	    }
	    cap = (size_t) w;
	} else {
	    return TCL_CONTINUE;	/* -dedupe, option inconnue : couche Tcl */
	}
    }
    if (TclIsAnnotated(objv[0])) {
	return TCL_CONTINUE;
    }
    text = Tcl_GetStringFromObj(objv[0], &len);
    {
	Tcl_Obj *saved = Tcl_GetObjResult(interp);

	Tcl_IncrRefCount(saved);
	tp = TclTypeParse(interp, text, len);
	Tcl_SetObjResult(interp, saved);
	Tcl_DecrRefCount(saved);
    }
    /* la valeur doit être typée du type demandé, comme pour la couche Tcl
     * (qui lit ses champs par $x(champ)) */
    if (tp == NULL || TclAnnotInfo(objv[1], NULL, &vt, NULL, NULL) != 1
	    || !TclTypeSame(vt, tp) || BinFastAlign(tp, cap, 0) == 0) {
	return TCL_CONTINUE;
    }
    {
	const TclType *seen[64];
	int nseen = 0;

	if (!BinLinksCovered(tp, cap, seen, &nseen, 0)) {
	    return TCL_CONTINUE;
	}
    }
    probe.s = 1;
    hostBig = (probe.c[0] == 0);
    ctx.cap = cap;
    ctx.bigDefault = bigDefault;
    ctx.hostBig = hostBig;
    ctx.nmemo = 0;
    ctx.out = &out;
    ctx.late = NULL;
    ctx.nlate = ctx.maxlate = 0;
    ctx.wbase = 0;
    ctx.starts = NULL;
    ctx.nstarts = ctx.maxstarts = 0;
    ctx.pend = NULL;
    ctx.npend = ctx.maxpend = 0;
    rc = BinFastEnc(&ctx, tp, objv[1], NULL, NULL, 0, 0);
    if (rc == TCL_OK) {
	rc = BinFlushLinks(&ctx);
    }
    BinPendFree(&ctx, 0);
    if (ctx.pend != NULL) {
	Tcl_Free(ctx.pend);
    }
    if (ctx.starts != NULL) {
	Tcl_Free(ctx.starts);
    }
    for (i = 0; i < ctx.nlate; i++) {
	/* at(...) : comme la couche Tcl, dans l'ordre, des zéros jusqu'à la
	 * position si la sortie est plus courte, puis les octets par-dessus */
	BinLate *l = &ctx.late[i];

	if (rc == TCL_OK) {
	    if (l->off > out.len) {
		BinBufPut(&out, NULL, l->off - out.len);
	    }
	    if (l->off + l->buf.len > out.len) {
		BinBufPut(&out, NULL, l->off + l->buf.len - out.len);
	    }
	    if (l->buf.len > 0) {
		memcpy(out.p + l->off, l->buf.p, l->buf.len);
	    }
	}
	if (l->buf.p != NULL) {
	    Tcl_Free(l->buf.p);
	}
    }
    if (ctx.late != NULL) {
	Tcl_Free(ctx.late);
    }
    if (rc == TCL_OK) {
	Tcl_SetObjResult(interp, Tcl_NewByteArrayObj(out.p, (Tcl_Size) out.len));
    }
    if (out.p != NULL) {
	Tcl_Free(out.p);
    }
    return rc;
}

/* --------------------------------------------------------------------
 * Décodage en C, même domaine que l'encodage : dispositions fixes.
 *
 * La valeur rendue a la forme de celle de la couche Tcl (vérifiée par
 * comparaison des représentations internes) :
 *   - scalaires : entiers et doubles nus ;
 *   - liste : liste nue de ses éléments ;
 *   - produit : liste de ses champs, ANNOTÉE de son type, sauf quand il est
 *     lui-même la valeur d'un champ (le constructeur retire l'annotation
 *     d'un champ, set {T}V champ $v ...).
 * Le décodage n'a d'effet qu'en cas de succès (-consumed compris).
 * -------------------------------------------------------------------- */

typedef struct {
    BinCtx b;
    Tcl_Interp *interp;
    const unsigned char *p;
    size_t len, pos, base;
    int strict;
    const TclType *refT[BIN_MEMO];
    Tcl_Obj *refO[BIN_MEMO];
    int nref;
    int linkdepth;		/* -1 : Inf (seul cas couvert) */
    size_t *starts;		/* débuts des structures englobantes */
    int nstarts, maxstarts;
    size_t chain[512];		/* cibles en cours (cycles ; liste chaînée :
				 * au-delà, la couche Tcl) */
    int nchain;
} BinDec;

static Tcl_Obj *
BinDecRef(BinDec *d, const TclType *tp)
{
    int k;

    for (k = 0; k < d->nref; k++) {
	if (d->refT[k] == tp) {
	    return d->refO[k];
	}
    }
    if (d->nref < BIN_MEMO) {
	d->refT[d->nref] = tp;
	d->refO[d->nref] = TclTypeRefFor(d->interp, (TclType *) tp, -1);
	return d->refO[d->nref++];
    }
    return TclTypeRefFor(d->interp, (TclType *) tp, -1);
}

static int
BinDecPad(BinDec *d, size_t al)
{
    size_t rel = d->pos - d->base, n, k;

    if (al <= 1 || rel % al == 0) {
	return TCL_OK;
    }
    n = al - rel % al;
    if (d->pos + n > d->len) {
	return TCL_CONTINUE;
    }
    if (d->strict) {
	for (k = 0; k < n; k++) {
	    if (d->p[d->pos + k] != 0) {
		return TCL_CONTINUE;	/* le message : couche Tcl */
	    }
	}
    }
    d->pos += n;
    return TCL_OK;
}

static int BinFastDec(BinDec *d, const TclType *tp, int asField,
	Tcl_Obj **vals, const TclType *encl, Tcl_Size nvals, int depth,
	Tcl_Obj **resPtr);

/* Lecture : la taille ou le nombre (préfixe lu, ou expression sur les
 * champs déjà lus). TCL_OK ou TCL_CONTINUE. */
static int
BinDynRead(BinDec *d, const TclBinDyn *dyn, const TclType *encl,
	Tcl_Obj **vals, Tcl_Size nvals, Tcl_WideInt *wantPtr)
{
    if (dyn->kind == TCLDYN_PREFIX) {
	Tcl_Obj *o = NULL;
	int rc = BinFastDec(d, dyn->pre, 1, NULL, NULL, 0, 1, &o);

	if (rc != TCL_OK) {
	    return rc;
	}
	Tcl_IncrRefCount(o);
	rc = (Tcl_GetWideIntFromObj(NULL, o, wantPtr) == TCL_OK
		&& *wantPtr >= 0) ? TCL_OK : TCL_CONTINUE;	/* u64 > 2^63 */
	Tcl_DecrRefCount(o);
	return rc;
    }
    return BinDynExpr(dyn, encl, vals, nvals, wantPtr);
}

/* Lit l'adresse d'un lien ; *nullPtr si c'est la valeur nulle, sinon
 * *targetPtr = position absolue de la cible. */
static int
BinLinkRead(BinDec *d, const TclType *tp, int *nullPtr, size_t *targetPtr,
	int depth)
{
    const TclBinLink *lk = tp->binLink;
    const char *nt = BinLinkNull(tp);
    size_t here = d->pos, origin;
    Tcl_Obj *a = NULL;
    Tcl_WideInt off, nv;
    int rc;

    if (d->linkdepth >= 0) {
	return TCL_CONTINUE;		/* -linkdepth N : couche Tcl */
    }
    rc = BinFastDec(d, lk->repr, 1, NULL, NULL, 0, depth + 1, &a);
    if (rc != TCL_OK) {
	return rc;
    }
    Tcl_IncrRefCount(a);
    rc = Tcl_GetWideIntFromObj(NULL, a, &off);
    Tcl_DecrRefCount(a);
    if (rc != TCL_OK) {
	return TCL_CONTINUE;
    }
    *nullPtr = 0;
    if (nt != NULL) {
	Tcl_Obj *n = Tcl_NewStringObj(nt, -1);

	Tcl_IncrRefCount(n);
	rc = Tcl_GetWideIntFromObj(NULL, n, &nv);
	Tcl_DecrRefCount(n);
	if (rc != TCL_OK) {
	    return TCL_CONTINUE;
	}
	if (nv == off) {
	    *nullPtr = 1;
	    return TCL_OK;
	}
    }
    if (!BinOriginPos(lk->origin, d->starts, d->nstarts, here, d->base,
	    &origin)) {
	return TCL_CONTINUE;
    }
    if ((off < 0 && (size_t) (-off) > origin - d->base)
	    || (off > 0 && (size_t) off > d->len - origin)) {
	return TCL_CONTINUE;		/* avant les données, ou au-delà */
    }
    *targetPtr = (size_t) ((Tcl_WideInt) origin + off);
    return TCL_OK;
}

/* La valeur d'un lien : nul (opt : none) ou cible lue ; le curseur revient
 * où il était. */
static int
BinLinkValue(BinDec *d, const TclType *tp, int isNull, size_t target,
	int asField, Tcl_Obj **vals, const TclType *encl, Tcl_Size nvals,
	int depth, Tcl_Obj **resPtr)
{
    int someIdx = -1, noneIdx = -1, rc, k;
    const TclType *some = BinLinkSome(tp, &someIdx, &noneIdx), *t;
    size_t save = d->pos, *ss = d->starts;
    int sns = d->nstarts, sms = d->maxstarts;
    Tcl_Obj *v = NULL;

    if (isNull) {
	if (some == NULL) {
	    return TCL_CONTINUE;	/* champ à défaut : couche Tcl */
	}
	/* comme field : le constructeur de la couche Tcl garde le contenu nu
	 * d'une somme opt ; ailleurs, la valeur annotée de mkSum */
	{
	    /* v16w : la valeur nulle est "none" (une somme balisée) */
	    /* v17z : la valeur nue, le littéral "none" */
	    Tcl_Obj *nv = TclSumTagged(tp) ? TclSumMake(tp, noneIdx, NULL)
		    : (tp->fields[noneIdx].literal != NULL)
		    ? Tcl_DuplicateObj(tp->fields[noneIdx].literal)
		    : Tcl_NewObj();

	    *resPtr = asField ? nv : TclNewAnnotatedOwn(nv,
		    TclTypeRefFor(d->interp, (TclType *) tp, noneIdx));
	}
	return TCL_OK;
    }
    for (k = 0; k < d->nchain; k++) {
	if (d->chain[k] == target) {
	    return TCL_CONTINUE;	/* cycle : le message, couche Tcl */
	}
    }
    if (d->nchain >= 512) {
	return TCL_CONTINUE;
    }
    d->chain[d->nchain++] = target;
    t = (some != NULL) ? some : tp->binLink->target;
    d->pos = target;
    d->starts = NULL;			/* starts {} pour la cible */
    d->nstarts = d->maxstarts = 0;
    /* la profondeur des types repart de 1 : une liste chaînée n'est bornée
     * que par la chaîne */
    (void) depth;
    rc = BinFastDec(d, t, (some != NULL) ? 1 : asField, vals, encl, nvals,
	    1, &v);
    if (d->starts != NULL) {
	Tcl_Free(d->starts);
    }
    d->starts = ss;
    d->nstarts = sns;
    d->maxstarts = sms;
    d->pos = save;
    d->nchain--;
    if (rc != TCL_OK) {
	return rc;
    }
    if (some != NULL && TclSumTagged(tp)) {
	v = TclSumMake(tp, someIdx, v);	/* v16w : "some charge" */
    }
    *resPtr = (some != NULL && !asField) ? TclNewAnnotatedOwn(v,
	    TclTypeRefFor(d->interp, (TclType *) tp, someIdx)) : v;
    return TCL_OK;
}

/* asField : la valeur est celle d'un champ (produit rendu sans annotation) */
static int
BinFastDec(BinDec *d, const TclType *tp, int asField, Tcl_Obj **vals,
	const TclType *encl, Tcl_Size nvals, int depth, Tcl_Obj **resPtr)
{
    Tcl_Size i, n;
    Tcl_Obj **elv, *lst;
    int rc;

    if (depth > 32) {
	return TCL_CONTINUE;
    }
    if (tp->binLink != NULL) {
	/* un lien hors d'un produit (élément de liste, cible) : suivi tout
	 * de suite */
	size_t target = 0;
	int isNull = 0;

	rc = BinLinkRead(d, tp, &isNull, &target, depth);
	if (rc != TCL_OK) {
	    return rc;
	}
	return BinLinkValue(d, tp, isNull, target, asField, vals, encl, nvals,
		depth, resPtr);
    }
    if (tp->binAt != NULL) {
	/* at(EXPR).T : lu à la position EXPR (depuis le début de la valeur
	 * lue) ; le curseur séquentiel ne bouge pas */
	Tcl_WideInt off;
	size_t save = d->pos;

	if (tp->binAtBody == NULL || BinExprValue(tp->binAt, encl, vals, nvals,
		&off) != TCL_OK || (Tcl_WideUInt) off > d->len - d->base) {
	    return TCL_CONTINUE;
	}
	d->pos = d->base + (size_t) off;
	rc = BinFastDec(d, tp->binAtBody, asField, vals, encl, nvals,
		depth + 1, resPtr);
	d->pos = save;
	return rc;
    }
    if (tp->kind == TCLT_SUM && tp->binTag != NULL) {
	/* somme balisée : la balise (champ déjà lu) choisit la variante ; la
	 * valeur garde son annotation (la variante), même comme champ */
	int var = BinTagVariant(tp, encl, vals, nvals);
	Tcl_Obj *payload;

	if (var < 0 || tp->fields[var].type == NULL) {
	    return TCL_CONTINUE;		/* le message : couche Tcl */
	}
	rc = BinFastDec(d, tp->fields[var].type, 1, NULL, NULL, 0, depth + 1,
		&payload);
	if (rc != TCL_OK) {
	    return rc;
	}
	*resPtr = TclNewAnnotatedOwn(payload,
		TclTypeRefFor(d->interp, (TclType *) tp, var));
	return TCL_OK;
    }
    {
	Tcl_Size ll = BinFastLit(tp);

	if (ll >= 0) {
	    /* un des littéraux, octet pour octet ; sinon la couche Tcl (et
	     * son message) */
	    Tcl_Obj *got;

	    if (d->pos + (size_t) ll > d->len) {
		return TCL_CONTINUE;
	    }
	    got = Tcl_NewByteArrayObj(d->p + d->pos, ll);
	    Tcl_IncrRefCount(got);
	    for (i = 0; i < tp->nfields; i++) {
		if (strcmp(Tcl_GetString(got),
			Tcl_GetString(tp->fields[i].literal)) == 0) {
		    break;
		}
	    }
	    if (i == tp->nfields) {
		Tcl_DecrRefCount(got);
		return TCL_CONTINUE;
	    }
	    d->pos += (size_t) ll;
	    *resPtr = Tcl_NewStringObj(Tcl_GetString(got), -1);
	    Tcl_DecrRefCount(got);
	    return TCL_OK;
	}
    }
    if (BinFastString(tp)) {
	const unsigned char *q = d->p + d->pos;
	size_t take, adv;

	if (tp->binKind == TCLBIN_CSTRING) {
	    size_t w = (size_t) BinNulWidth(tp->binEnc), k;

	    for (k = 0; d->pos + k + w <= d->len; k += w) {
		if (q[k] == 0 && (w == 1 || q[k + 1] == 0)) {
		    break;
		}
	    }
	    if (d->pos + k + w > d->len) {
		return TCL_CONTINUE;		/* pas de zéro final */
	    }
	    take = k;
	    adv = k + w;
	} else if (tp->binDyn != NULL) {
	    /* string(raw,$len), string(utf-8,int(u,16,be)) */
	    Tcl_WideInt want;

	    rc = BinDynRead(d, tp->binDyn, encl, vals, nvals, &want);
	    if (rc != TCL_OK) {
		return rc;
	    }
	    q = d->p + d->pos;		/* après le préfixe */
	    if ((Tcl_WideUInt) want > (Tcl_WideUInt) (d->len - d->pos)) {
		return TCL_CONTINUE;	/* données tronquées : couche Tcl */
	    }
	    take = adv = (size_t) want;
	} else {
	    take = adv = (size_t) tp->binSize;
	    if (d->pos + take > d->len) {
		return TCL_CONTINUE;
	    }
	}
	if (tp->binKind == TCLBIN_BYTES) {
	    *resPtr = Tcl_NewByteArrayObj(q, (Tcl_Size) take);
	} else {
	    Tcl_Encoding enc = Tcl_GetEncoding(NULL, tp->binEnc);
	    Tcl_DString ds;
	    Tcl_Size len;
	    const char *str;
	    int erc;

	    if (enc == NULL) {
		return TCL_CONTINUE;
	    }
	    Tcl_DStringInit(&ds);
	    erc = Tcl_ExternalToUtfDStringEx(NULL, enc, (const char *) q,
		    (Tcl_Size) take, TCL_ENCODING_PROFILE_STRICT, &ds, NULL);
	    Tcl_FreeEncoding(enc);
	    if (erc != TCL_OK) {
		Tcl_DStringFree(&ds);
		return TCL_CONTINUE;
	    }
	    str = Tcl_DStringValue(&ds);
	    len = Tcl_DStringLength(&ds);
	    if (tp->binKind == TCLBIN_STR && tp->binDyn == NULL) {
		/* taille fixe : les zéros de fin sont du remplissage
		 * (string trimright \x00 ; U+0000 s'écrit C0 80) */
		while (len >= 2 && (unsigned char) str[len - 2] == 0xC0
			&& (unsigned char) str[len - 1] == 0x80) {
		    len -= 2;
		}
		while (len >= 1 && str[len - 1] == '\0') {
		    len--;
		}
	    }
	    *resPtr = Tcl_NewStringObj(str, len);
	    Tcl_DStringFree(&ds);
	}
	d->pos += adv;
	return TCL_OK;
    }
    if (BinFastScalar(tp)) {
	size_t sz = (size_t) tp->binSize, k;
	const unsigned char *q = d->p + d->pos;
	int big = tp->binEnd == TCLBIN_BE
		|| (tp->binEnd == TCLBIN_AUTO && d->b.bigDefault);
	unsigned char buf[8];

	if (d->pos + sz > d->len) {
	    return TCL_CONTINUE;
	}
	d->pos += sz;
	if (tp->binKind == TCLBIN_FLOAT) {
	    for (k = 0; k < sz; k++) {
		buf[k] = q[(big != d->b.hostBig) ? sz - 1 - k : k];
	    }
	    if (sz == 4) {
		float f;

		memcpy(&f, buf, 4);
		*resPtr = Tcl_NewDoubleObj((double) f);
	    } else {
		double x;

		memcpy(&x, buf, 8);
		*resPtr = Tcl_NewDoubleObj(x);
	    }
	} else {
	    unsigned long long u = 0;

	    for (k = 0; k < sz; k++) {
		u |= (unsigned long long) q[big ? sz - 1 - k : k] << (8 * k);
	    }
	    if (tp->binKind == TCLBIN_SINT) {
		if (sz < 8 && (u >> (8 * sz - 1)) & 1) {
		    u |= ~0ULL << (8 * sz);	/* extension du signe */
		}
		*resPtr = Tcl_NewWideIntObj((Tcl_WideInt) u);
	    } else if (sz == 8) {
		*resPtr = Tcl_NewWideUIntObj((Tcl_WideUInt) u);
	    } else {
		*resPtr = Tcl_NewWideIntObj((Tcl_WideInt) u);
	    }
	}
	return TCL_OK;
    }
    if (tp->kind == TCLT_LIST) {
	Tcl_WideInt want;

	if (tp->binDyn != NULL) {
	    rc = BinDynRead(d, tp->binDyn, encl, vals, nvals, &want);
	    if (rc != TCL_OK) {
		return rc;
	    }
	} else {
	    want = tp->arity;
	}
	if (want < 0 || (size_t) want > d->len - d->pos) {
	    return TCL_CONTINUE;	/* taille absurde : couche Tcl */
	}
	n = (Tcl_Size) want;
	if (!d->strict && tp->elem != NULL) {
	    /* liste qui serait en cases, à la disposition binaire : les
	     * scalaires sont copiés dans les cases, sans objet par élément */
	    size_t off[BIN_FLAT_MAX], stride;
	    int size[BIN_FLAT_MAX], ns;
	    unsigned char *cells;

	    /* déjà aligné (champ précédé de son remplissage) ; après un
	     * préfixe qui le désaligne : élément par élément, comme la
	     * couche Tcl */
	    if ((d->pos - d->base) % BinAlignOf(&d->b, tp->elem, depth + 1) == 0
		    && (ns = BinCellsMatch(&d->b, tp->elem, &stride, off,
			size)) > 0
		    && (size_t) n * stride <= d->len - d->pos
		    && (lst = TclCompactNew((TclType *) tp, n, &cells))
			!= NULL) {
		BinCopyCells(cells, d->p + d->pos, n, stride, ns, off, size);
		d->pos += (size_t) n * stride;
		*resPtr = lst;
		return TCL_OK;
	    }
	}
	lst = Tcl_NewListObj(n, NULL);
	for (i = 0; i < n; i++) {
	    Tcl_Obj *e;

	    rc = BinFastDec(d, tp->elem, 0, NULL, NULL, 0, depth + 1, &e);
	    if (rc != TCL_OK) {
		TclDiscard(lst);
		return rc;
	    }
	    Tcl_ListObjAppendElement(NULL, lst, e);
	}
	*resPtr = lst;
	return TCL_OK;
    }
    /* produit */
    n = tp->nfields;
    elv = (Tcl_Obj **) Tcl_Alloc((n ? n : 1) * sizeof(Tcl_Obj *));
    {
	/* liens : l'adresse à sa place, la cible APRÈS tous les champs (ses
	 * tailles peuvent citer des champs qui suivent), comme la couche Tcl */
	size_t *tgt = (size_t *) Tcl_Alloc((n ? n : 1) * sizeof(size_t));
	int ns0 = d->nstarts, nlinks = 0;

	for (i = 0; i < n; i++) {
	    const TclType *ft = tp->fields[i].type;

	    rc = BinDecPad(d, BinAlignOf(&d->b, ft, depth + 1));
	    if (rc == TCL_OK && i == 0) {
		BinStartPush(&d->starts, &d->nstarts, &d->maxstarts, d->pos);
	    }
	    if (rc == TCL_OK && ft->binLink != NULL) {
		int isNull = 0;

		tgt[i] = 0;
		rc = BinLinkRead(d, ft, &isNull, &tgt[i], depth + 1);
		if (rc == TCL_OK && isNull) {
		    rc = BinLinkValue(d, ft, 1, 0, 1, NULL, NULL, 0, depth + 1,
			    &elv[i]);
		    tgt[i] = (size_t) -1;	/* déjà lu (nul) */
		} else if (rc == TCL_OK) {
		    elv[i] = Tcl_NewObj();	/* "" en attendant, comme fv$i */
		    nlinks++;
		}
	    } else if (rc == TCL_OK) {
		tgt[i] = (size_t) -1;
		rc = BinFastDec(d, ft, 1, elv, tp, i, depth + 1, &elv[i]);
	    }
	    if (rc != TCL_OK) {
		Tcl_Size j;

		for (j = 0; j < i; j++) {
		    Tcl_DecrRefCount(elv[j]);	/* référence prise ci-dessous */
		}
		Tcl_Free(elv);
		Tcl_Free(tgt);
		d->nstarts = ns0;
		return rc;
	    }
	    Tcl_IncrRefCount(elv[i]);
	}
	d->nstarts = ns0;
	for (i = 0; nlinks > 0 && i < n; i++) {
	    Tcl_Obj *lv = NULL;

	    if (tgt[i] == (size_t) -1) {
		continue;
	    }
	    rc = BinLinkValue(d, tp->fields[i].type, 0, tgt[i], 1, elv, tp, n,
		    depth + 1, &lv);
	    if (rc != TCL_OK) {
		for (i = 0; i < n; i++) {
		    Tcl_DecrRefCount(elv[i]);
		}
		Tcl_Free(elv);
		Tcl_Free(tgt);
		return rc;
	    }
	    Tcl_IncrRefCount(lv);
	    Tcl_DecrRefCount(elv[i]);
	    elv[i] = lv;
	}
	Tcl_Free(tgt);
    }
    rc = BinDecPad(d, BinAlignOf(&d->b, tp, depth));
    if (rc != TCL_OK) {
	for (i = 0; i < n; i++) {
	    Tcl_DecrRefCount(elv[i]);
	}
	Tcl_Free(elv);
	return rc;
    }
    lst = Tcl_NewListObj(n, elv);
    for (i = 0; i < n; i++) {
	Tcl_DecrRefCount(elv[i]);
    }
    Tcl_Free(elv);
    *resPtr = asField ? lst : TclNewAnnotatedOwn(lst, BinDecRef(d, tp));
    return TCL_OK;
}

/* type binary decode TYPE DATA ?-offset N? ?-endian E? ?-align A?
 * ?-strictpad B? ?-linkdepth D? ?-consumed VAR? */
static int
BinDecodeFast(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    const char *flag = Tcl_GetVar2(interp, "tcl_typebinaryc", NULL,
	    TCL_GLOBAL_ONLY);
    TclType *tp;
    BinDec d;
    union { unsigned short s; unsigned char c[2]; } probe;
    Tcl_Size i, len;
    Tcl_WideInt off = 0;
    Tcl_Obj *consumed = NULL, *res = NULL;
    const char *text;
    unsigned char *bytes;
    int rc, linkdepth = -1;

    if ((flag != NULL && strcmp(flag, "0") == 0) || objc < 2 || objc % 2) {
	return TCL_CONTINUE;
    }
    memset(&d, 0, sizeof(d));
    d.b.cap = 1;
    linkdepth = -1;
    for (i = 2; i < objc; i += 2) {
	const char *o = Tcl_GetString(objv[i]), *a = Tcl_GetString(objv[i + 1]);
	Tcl_WideInt w;

	if (strcmp(o, "-endian") == 0 && strcmp(a, "little") == 0) {
	    d.b.bigDefault = 0;
	} else if (strcmp(o, "-endian") == 0 && strcmp(a, "big") == 0) {
	    d.b.bigDefault = 1;
	} else if (strcmp(o, "-align") == 0 && strcmp(a, "packed") == 0) {
	    d.b.cap = 1;
	} else if (strcmp(o, "-align") == 0 && strcmp(a, "natural") == 0) {
	    d.b.cap = 8;
	} else if (strcmp(o, "-align") == 0) {
	    if (Tcl_GetWideIntFromObj(NULL, objv[i + 1], &w) != TCL_OK
		    || w < 1 || (w & (w - 1)) != 0) {
		return TCL_CONTINUE;
	    }
	    d.b.cap = (size_t) w;
	} else if (strcmp(o, "-offset") == 0) {
	    if (Tcl_GetWideIntFromObj(NULL, objv[i + 1], &off) != TCL_OK
		    || off < 0) {
		return TCL_CONTINUE;
	    }
	} else if (strcmp(o, "-strictpad") == 0) {
	    if (Tcl_GetBooleanFromObj(NULL, objv[i + 1], &d.strict) != TCL_OK) {
		d.strict = 0;		/* string is true -strict : faux */
	    }
	} else if (strcmp(o, "-linkdepth") == 0) {
	    /* sans lien, la profondeur ne joue pas ; une valeur fausse donne
	     * son message par la couche Tcl ; une profondeur finie, avec un
	     * lien : la couche Tcl (BinLinkRead) */
	    if (strcmp(a, "Inf") != 0 && (Tcl_GetWideIntFromObj(NULL,
		    objv[i + 1], &w) != TCL_OK || w < 0)) {
		return TCL_CONTINUE;
	    }
	    linkdepth = (strcmp(a, "Inf") == 0) ? -1 : (int) (w > 1000000 ? 1000000 : w);
	} else if (strcmp(o, "-consumed") == 0) {
	    consumed = (a[0] != '\0') ? objv[i + 1] : NULL;
	} else {
	    return TCL_CONTINUE;
	}
    }
    if (TclIsAnnotated(objv[0])) {
	return TCL_CONTINUE;
    }
    text = Tcl_GetStringFromObj(objv[0], &i);
    {
	Tcl_Obj *saved = Tcl_GetObjResult(interp);

	Tcl_IncrRefCount(saved);
	tp = TclTypeParse(interp, text, i);
	Tcl_SetObjResult(interp, saved);
	Tcl_DecrRefCount(saved);
    }
    /* un résultat produit seulement : les autres passent par set {T}V */
    if (tp == NULL || tp->kind != TCLT_PRODUCT
	    || BinFastAlign(tp, d.b.cap, 0) == 0) {
	return TCL_CONTINUE;
    }
    {
	const TclType *seen[64];
	int nseen = 0;

	if (!BinLinksCovered(tp, d.b.cap, seen, &nseen, 0)) {
	    return TCL_CONTINUE;
	}
    }
    d.linkdepth = linkdepth;
    /*
     * Les octets seulement maintenant : convertir les données d'un type que
     * le codec C ne couvre pas les ferait changer de représentation à
     * chaque appel (tableau d'octets ici, chaîne dans la couche Tcl : tout
     * le fichier converti dans les deux sens).
     */
    bytes = Tcl_GetBytesFromObj(NULL, objv[1], &len);
    if (bytes == NULL || (Tcl_WideInt) len < off) {
	return TCL_CONTINUE;
    }
    probe.s = 1;
    d.b.hostBig = (probe.c[0] == 0);
    d.interp = interp;
    d.p = bytes;
    d.len = (size_t) len;
    d.pos = d.base = (size_t) off;
    rc = BinFastDec(&d, tp, 0, NULL, NULL, 0, 0, &res);
    if (d.starts != NULL) {
	Tcl_Free(d.starts);
    }
    if (rc != TCL_OK) {
	return rc;
    }
    if (consumed != NULL && Tcl_ObjSetVar2(interp, consumed, NULL,
	    Tcl_NewWideIntObj((Tcl_WideInt) d.pos), TCL_LEAVE_ERR_MSG) == NULL) {
	TclDiscard(res);
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, res);
    return TCL_OK;
}

int
TclTypeBinaryCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    TclType *tp;
    Tcl_Obj *r, *vis, *content = NULL, *raw = NULL;
    Tcl_Size len;
    const char *text;
    int kind;

    if (objc < 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "type");
	return TCL_ERROR;
    }

    /* Un verbe d'action (decode, encode, deref, space), sauf si c'est le nom
     * d'un type et qu'il n'y a pas d'autre argument. */
    if (!TclIsAnnotated(objv[2])) {
	int i;

	text = Tcl_GetStringFromObj(objv[2], &len);
	for (i = 0; binVerbs[i] != NULL; i++) {
	    if (strcmp(text, binVerbs[i]) == 0) {
		int isType = 0;

		if (objc == 3) {
		    Tcl_Obj *saved = Tcl_GetObjResult(interp);

		    Tcl_IncrRefCount(saved);
		    isType = (TclTypeParse(interp, text, len) != NULL);
		    Tcl_SetObjResult(interp, saved);
		    Tcl_DecrRefCount(saved);
		}
		if (!isType) {
		    if (strcmp(binVerbs[i], "encode") == 0) {
			int frc = BinEncodeFast(interp, objc - 3, objv + 3);

			if (frc != TCL_CONTINUE) {
			    return frc;
			}
		    }
		    if (strcmp(binVerbs[i], "decode") == 0) {
			int frc = BinDecodeFast(interp, objc - 3, objv + 3);

			if (frc != TCL_CONTINUE) {
			    return frc;
			}
		    }
		    return BinCallFb(interp, "::fb::filebinary", NULL,
			    objc - 3, objv + 3, binVerbs[i]);
		}
	    }
	}
    }

    /* Une interrogation : annotation locale sur l'argument de type. */
    kind = TclAnnotInfo(objv[2], &content, NULL, NULL, &raw);
    if (kind == 2 && raw != NULL) {
	const char *q = Tcl_GetString(raw);
	size_t ql = strlen(q);

	if (strcmp(q, "sizeof?") == 0) {
	    return BinCallFb(interp, "::fb::sizeof", content, objc - 3,
		    objv + 3, NULL);
	}
	if (strcmp(q, "is?") == 0) {
	    if (objc < 4) {
		Tcl_WrongNumArgs(interp, 2, objv, "{is?}type data ?options?");
		return TCL_ERROR;
	    }
	    return BinCallFb(interp, "::fb::isvalid", content, objc - 3,
		    objv + 3, NULL);
	}
	if (strcmp(q, "what?") != 0 && ql > 0 && q[ql - 1] == '?') {
	    ERR(interp, "BIN", "unknown question \"%s\": must be is?, sizeof? "
		    "or what?", q);
	    return TCL_ERROR;
	}
    }
    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "type");
	return TCL_ERROR;
    }
    text = Tcl_GetStringFromObj(objv[2], &len);
    tp = TclTypeParse(interp, text, len);
    if (tp == NULL) {
	return TCL_ERROR;
    }
    vis = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(vis);
    if (TclTypeBinRepr(interp, tp, 0, vis, &r) != TCL_OK) {
	Tcl_DecrRefCount(vis);
	return TCL_ERROR;
    }
    Tcl_DecrRefCount(vis);
    if (r == NULL) {
	ERR(interp, "BIN", "type \"%s\" has no binary representation (use "
		"int(u|s,n), double(n), string(enc,N|z), bitarray(n), a "
		"literal sum, list(N).T or a product of these)", tp->name);
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, r);
    return TCL_OK;
}

/*
 * Caractéristiques de la machine, telles que les voit le compilateur qui a
 * construit Tcl : l'alignement de chaque type fixe DANS UNE STRUCTURE
 * (offsetof sur {char c; T x;}), que tcl_platform ne donne pas (Linux i386 :
 * double et int64_t alignés sur 4). Sert au calcul de disposition des cases
 * (représentation compacte) et à "type c".
 */
/* Structures nommées : un type défini dans offsetof n'est pas portable. */
struct AbiI8 { char c; int8_t x; };
struct AbiI16 { char c; int16_t x; };
struct AbiI32 { char c; int32_t x; };
struct AbiI64 { char c; int64_t x; };
struct AbiF32 { char c; float x; };
struct AbiF64 { char c; double x; };
struct AbiPtr { char c; void *x; };
#define ABI_ALIGN(S) offsetof(struct S, x)

int
TclTypeAbiAlign(int isFloat, int bits)
{
    if (isFloat) {
	return bits == 32 ? (int) ABI_ALIGN(AbiF32) : (int) ABI_ALIGN(AbiF64);
    }
    switch (bits) {
    case 8:  return (int) ABI_ALIGN(AbiI8);
    case 16: return (int) ABI_ALIGN(AbiI16);
    case 32: return (int) ABI_ALIGN(AbiI32);
    case 64: return (int) ABI_ALIGN(AbiI64);
    case 0:  return (int) ABI_ALIGN(AbiPtr);	/* un pointeur */
    }
    return 1;
}

int
TclTypeAbiObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    static const struct { const char *n; int f, b, size; } t[] = {
	{"i8", 0, 8, 1}, {"i16", 0, 16, 2}, {"i32", 0, 32, 4},
	{"i64", 0, 64, 8}, {"f32", 1, 32, 4}, {"f64", 1, 64, 8},
	{"ptr", 0, 0, (int) sizeof(void *)}
    };
    Tcl_Obj *res = Tcl_NewDictObj(), *al = Tcl_NewDictObj();
    Tcl_Obj *sz = Tcl_NewDictObj();
    union { uint16_t u; unsigned char c[2]; } bo;
    size_t i;

    (void) clientData;
    if (objc != 1) {
	Tcl_WrongNumArgs(interp, 1, objv, "");
	return TCL_ERROR;
    }
    bo.u = 1;
    for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
	Tcl_DictObjPut(NULL, al, Tcl_NewStringObj(t[i].n, -1),
		Tcl_NewIntObj(TclTypeAbiAlign(t[i].f, t[i].b)));
	Tcl_DictObjPut(NULL, sz, Tcl_NewStringObj(t[i].n, -1),
		Tcl_NewIntObj(t[i].size));
    }
    Tcl_DictObjPut(NULL, res, Tcl_NewStringObj("byteOrder", -1),
	    Tcl_NewStringObj(bo.c[0] ? "little" : "big", -1));
    Tcl_DictObjPut(NULL, res, Tcl_NewStringObj("pointer", -1),
	    Tcl_NewIntObj((int) sizeof(void *)));
    Tcl_DictObjPut(NULL, res, Tcl_NewStringObj("size", -1), sz);
    Tcl_DictObjPut(NULL, res, Tcl_NewStringObj("align", -1), al);
    Tcl_SetObjResult(interp, res);
    return TCL_OK;
}
