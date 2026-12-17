/*
 * tclTypeAlgebraic.c --
 *
 *	Les types algébriques : les produits (champs, membres /m, défauts et
 *	remplissage) et les sommes (variantes, étiquettes, recouvrement, tri,
 *	décodage et fabrication d'une valeur). Ce qui sert à toutes les sortes
 *	de types (validation, inclusion) reste dans tclTypes.c. TIP « Types ».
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

Tcl_Size
TclTypeFieldIndex(const TclType *tp, const char *name)
{
    Tcl_Size i;

    for (i = 0; i < tp->nfields; i++) {
	if (tp->fields[i].name != NULL
		&& strcmp(Tcl_GetString(tp->fields[i].name), name) == 0) {
	    return i;
	}
    }
    return -1;
}

/*
 * v18b : les types de variante. S/v est une somme qui a les variantes de S
 * mais n'en permet qu'une, v ; une valeur de S/v est une valeur de S (son
 * annotation nomme S et v, TypeRefObj). S/v/w restreint aussi la charge :
 * la variante w de la somme qu'est la charge de v.
 */

/* L'indice du membre NAME de tp (variante nommée ou littéral), ou -1. */
Tcl_Size
TclTypeMemberIndex(const TclType *tp, const char *name, Tcl_Size len)
{
    Tcl_Size i;

    if (len < 0) {
	len = (Tcl_Size) strlen(name);
    }
    for (i = 0; i < tp->nfields; i++) {
	Tcl_Size nl;
	const char *nm;

	if (tp->fields[i].name != NULL) {
	    nm = Tcl_GetStringFromObj(tp->fields[i].name, &nl);
	} else if (tp->kind == TCLT_SUM && tp->fields[i].literal != NULL) {
	    nm = Tcl_GetStringFromObj(tp->fields[i].literal, &nl);
	} else {
	    continue;
	}
	if (nl == len && memcmp(nm, name, len) == 0) {
	    return i;
	}
    }
    return -1;
}

/* v18b : un nom de membre écrit après « / » : tel quel si c'est un nom,
 * sinon entre guillemets (un littéral : binop/"+", pi/"3.14159") */
void
TclTypeAppendMemberName(Tcl_DString *ds, const char *name)
{
    const char *p;
    int plain = (name[0] != '\0');

    for (p = name; *p != '\0'; p++) {
	if (!TclTypeIsNameChar(*p)) {
	    plain = 0;
	    break;
	}
    }
    if (plain) {
	Tcl_DStringAppend(ds, name, -1);
	return;
    }
    Tcl_DStringAppend(ds, "\"", 1);
    for (p = name; *p != '\0'; p++) {
	if (*p == '"' || *p == '\\') {
	    Tcl_DStringAppend(ds, "\\", 1);
	}
	Tcl_DStringAppend(ds, p, 1);
    }
    Tcl_DStringAppend(ds, "\"", 1);
}

/* Le nom d'un membre (variante nommée, ou littéral) */
const char *
TclTypeMemberName(const TclType *tp, Tcl_Size i)
{
    return tp->fields[i].name != NULL ? Tcl_GetString(tp->fields[i].name)
	    : tp->fields[i].literal != NULL
	    ? Tcl_GetString(tp->fields[i].literal) : "?";
}

/*
 * Le type de variante (sum, idx), charge restreinte à payload (NULL : la
 * charge déclarée). sum est une somme racine (pas un type de variante).
 */
TclType *
TclTypeVariantOf(TclType *sum, Tcl_Size idx, TclType *payload)
{
    TypeData *d = sum->owner;
    TclType *vt;
    Tcl_DString name;
    Tcl_Size i;

    if (sum->variantOf != NULL) {
	if (idx != sum->variantIdx) {
	    return NULL;
	}
	if (payload == NULL) {
	    return sum;
	}
	sum = sum->variantOf;
    }
    if (payload == sum->fields[idx].type) {
	payload = NULL;
    }
    if (payload == NULL && sum->variants != NULL
	    && sum->variants[idx] != NULL) {
	return sum->variants[idx];
    }
    Tcl_DStringInit(&name);
    Tcl_DStringAppend(&name, sum->name, -1);
    Tcl_DStringAppend(&name, "/", 1);
    TclTypeAppendMemberName(&name, TclTypeMemberName(sum, idx));
    if (payload != NULL) {
	/* la charge restreinte : son chemin de membres (temp/fahrenheit sous
	 * mesure/some : /fahrenheit) */
	const TclType *p = payload;

	while (p != NULL && p->variantOf != NULL) {
	    Tcl_DStringAppend(&name, "/", 1);
	    TclTypeAppendMemberName(&name, TclTypeMemberName(p->variantOf,
		    p->variantIdx));
	    p = p->fields[p->variantIdx].type;
	    if (p != NULL && p->variantOf == NULL) {
		break;
	    }
	}
	{
	    /* déjà interné ? (par son nom) */
	    Tcl_HashEntry *h = Tcl_FindHashEntry(&d->canon,
		    Tcl_DStringValue(&name));

	    if (h != NULL) {
		vt = (TclType *) Tcl_GetHashValue(h);
		if (vt->variantOf == sum && vt->variantIdx == idx
			&& vt->fields[idx].type == payload) {
		    Tcl_DStringFree(&name);
		    return vt;
		}
	    }
	}
    }
    vt = TclTypeNewType(d, TCLT_SUM, Tcl_DStringValue(&name));
    vt->sumMode = sum->sumMode;
    vt->variantOf = sum;
    vt->variantIdx = idx;
    vt->nfields = sum->nfields;
    vt->fields = (TclTypeField *) Tcl_Alloc(sum->nfields
	    * sizeof(TclTypeField));
    for (i = 0; i < sum->nfields; i++) {
	vt->fields[i] = sum->fields[i];
	if (vt->fields[i].name != NULL) {
	    Tcl_IncrRefCount(vt->fields[i].name);
	}
	if (vt->fields[i].literal != NULL) {
	    Tcl_IncrRefCount(vt->fields[i].literal);
	}
	if (vt->fields[i].defval != NULL) {
	    Tcl_IncrRefCount(vt->fields[i].defval);
	}
	if (vt->fields[i].defcmd != NULL) {
	    Tcl_IncrRefCount(vt->fields[i].defcmd);
	}
    }
    if (payload != NULL) {
	int isNew;

	vt->fields[idx].type = payload;
	Tcl_SetHashValue(Tcl_CreateHashEntry(&d->canon,
		Tcl_DStringValue(&name), &isNew), vt);
    } else {
	if (sum->variants == NULL) {
	    sum->variants = (TclType **) Tcl_Alloc(sum->nfields
		    * sizeof(TclType *));
	    memset(sum->variants, 0, sum->nfields * sizeof(TclType *));
	}
	sum->variants[idx] = vt;
    }
    Tcl_DStringFree(&name);
    return vt;
}

/* Le type sous un nominal scalaire (une somme, un produit nommés le sont
 * eux-mêmes). */
static TclType *
MemberBase(TclType *tp)
{
    while (tp != NULL && tp->kind != TCLT_SUM && tp->kind != TCLT_PRODUCT
	    && tp->under != NULL) {
	tp = tp->under;
    }
    return tp;
}

/*
 * v18b : T/m1/m2... : les membres d'un type. Une somme : sa variante (un
 * type de variante) ; un type de variante : la variante de sa charge (la
 * charge est restreinte) ; un produit : le type du champ.
 */
TclType *
TclTypeMember(Tcl_Interp *interp, TypeData *d, TclType *tp, const char *p,
	Tcl_Size len)
{
    const char *end = p + len;

    (void) d;
    while (p < end) {
	const char *m, *q;
	Tcl_Size i;
	TclType *b;

	if (*p != '/') {
	    ERR(interp, "BADMEMBER", "bad member \"%.*s\"", (int) (end - p), p);
	    return NULL;
	}
	m = p + 1;
	if (m < end && *m == '"') {
	    /* /"a b" : un littéral entre guillemets */
	    Tcl_DString un;
	    const char *r;

	    Tcl_DStringInit(&un);
	    for (r = m + 1; r < end && *r != '"'; r++) {
		if (*r == '\\' && r + 1 < end) {
		    r++;
		}
		Tcl_DStringAppend(&un, r, 1);
	    }
	    if (r >= end) {
		Tcl_DStringFree(&un);
		ERR(interp, "BADMEMBER", "missing \" in member %.*s",
			(int) (end - p), p);
		return NULL;
	    }
	    q = r + 1;
	    b = MemberBase(tp);
	    if (b == NULL || b->kind != TCLT_SUM || b->variantOf != NULL
		    || (i = TclTypeMemberIndex(b, Tcl_DStringValue(&un),
			Tcl_DStringLength(&un))) < 0) {
		ERR(interp, "UNKNOWN", "%s has no variant %.*s", tp->name,
			(int) (q - m), m);
		Tcl_DStringFree(&un);
		return NULL;
	    }
	    Tcl_DStringFree(&un);
	    tp = TclTypeVariantOf(b, i, NULL);
	    p = q;
	    continue;
	}
	for (q = m; q < end && *q != '/'; q++) {
	}
	b = MemberBase(tp);
	if (b != NULL && b->variantOf != NULL) {
	    /* S/v/w : w est une variante de la charge de v */
	    TclType *pl = b->fields[b->variantIdx].type, *pb, *sub;

	    pb = MemberBase(pl);
	    if (pb == NULL || pb->kind != TCLT_SUM) {
		ERR(interp, "BADMEMBER", "%s: the value of variant %s is %s, "
			"not a sum: \"/%.*s\" names nothing in it", b->name,
			TclTypeMemberName(b->variantOf, b->variantIdx),
			pl != NULL ? pl->name : "a literal", (int) (q - m), m);
		return NULL;
	    }
	    sub = TclTypeMember(interp, d, pl, p, q - p);
	    if (sub == NULL) {
		return NULL;
	    }
	    tp = TclTypeVariantOf(b->variantOf, b->variantIdx, sub);
	} else if (b != NULL && b->kind == TCLT_SUM) {
	    i = TclTypeMemberIndex(b, m, q - m);
	    if (i < 0) {
		ERR(interp, "UNKNOWN", "%s has no variant \"%.*s\"", b->name,
			(int) (q - m), m);
		return NULL;
	    }
	    tp = TclTypeVariantOf(b, i, NULL);
	} else if (b != NULL && b->kind == TCLT_PRODUCT) {
	    i = TclTypeMemberIndex(b, m, q - m);
	    if (i < 0 || b->fields[i].type == NULL) {
		ERR(interp, "UNKNOWN", "%s has no field \"%.*s\"", b->name,
			(int) (q - m), m);
		return NULL;
	    }
	    tp = b->fields[i].type;
	} else {
	    ERR(interp, "BADMEMBER", "%s is neither a product nor a sum: "
		    "\"/%.*s\" names nothing in it", tp->name, (int) (q - m),
		    m);
	    return NULL;
	}
	if (tp == NULL) {
	    ERR(interp, "BADMEMBER", "bad member \"%.*s\"", (int) (q - m), m);
	    return NULL;
	}
	p = q;
    }
    return tp;
}

/* S($champ) : la somme S dont la variante est choisie par la valeur du champ
 * (déjà lu) du même produit ou d'un produit englobant. La variante est celle
 * dont le nom égale la valeur du champ ({int}1, {string}2 : étiquettes 1, 2). */
TclType *
TclTypesMakeTagged(Tcl_Interp *interp, TypeData *d, TclType *sum,
	const char *field, int isConst)
{
    Tcl_DString ds;
    Tcl_HashEntry *hPtr;
    TclType *tp;
    Tcl_Size i;
    int isNew;

    if (sum->kind != TCLT_SUM || sum->nfields == 0) {
	ERR(interp, "ARITY", "\"%s\": only a sum type can be chosen by a "
		"field value, as in %s($tag)", sum->name, sum->name);
	return NULL;
    }
    for (i = 0; i < sum->nfields; i++) {
	if (sum->fields[i].type == NULL) {
	    ERR(interp, "ARITY", "\"%s\" has a literal alternative: only a "
		    "sum whose variants all carry a value can be chosen by "
		    "a field", sum->name);
	    return NULL;
	}
    }
    Tcl_DStringInit(&ds);
    Tcl_DStringAppend(&ds, sum->name, TCL_AUTO_LENGTH);
    Tcl_DStringAppend(&ds, isConst ? "(" : "($", isConst ? 1 : 2);
    Tcl_DStringAppend(&ds, field, TCL_AUTO_LENGTH);
    Tcl_DStringAppend(&ds, ")", 1);
    hPtr = Tcl_CreateHashEntry(&d->canon, Tcl_DStringValue(&ds), &isNew);
    if (isNew) {
	tp = TclTypeNewType(d, TCLT_SUM, Tcl_DStringValue(&ds));
	tp->nominal = sum->nominal;
	TclTypeCopyInto(tp, sum);
	if (isConst) {
	    /* binTag "=nom" : sélecteur constant (paramètre de type) */

	    Tcl_DString tag;

	    Tcl_DStringInit(&tag);
	    Tcl_DStringAppend(&tag, "=", 1);
	    Tcl_DStringAppend(&tag, field, TCL_AUTO_LENGTH);
	    tp->binTag = TclTypesKeepText(d, Tcl_DStringValue(&tag),
		    (Tcl_Size) Tcl_DStringLength(&tag));
	    Tcl_DStringFree(&tag);
	} else {
	    tp->binTag = TclTypesKeepText(d, field, (Tcl_Size) strlen(field));
	}
	tp->binBase = (sum->binBase != NULL) ? sum->binBase : sum;
	Tcl_SetHashValue(hPtr, tp);
    } else {
	tp = (TclType *) Tcl_GetHashValue(hPtr);
    }
    Tcl_DStringFree(&ds);
    return tp;
}

int
TclTypeVariantIncludesType(const TclTypeField *fa, const TclType *b, int depth)
{
    if (fa->type == NULL) {
	return TclTypeLiteralFits(fa->literal, b);
    }
    return TclTypeIncludesD(fa->type, b, depth + 1);
}

int
TclTypeVariantIncludes(const TclTypeField *fa, const TclTypeField *fb)
{
    if (fa->type == NULL && fb->type == NULL) {
	return strcmp(Tcl_GetString(fa->literal),
		Tcl_GetString(fb->literal)) == 0;
    }
    if (fa->type == NULL) {
	return TclTypeLiteralFits(fa->literal, fb->type);
    }
    if (fb->type == NULL) {
	return 0;
    }
    return TclTypeIncludesD(fa->type, fb->type, 0);
}

int
TclTypeVariantAccepts(const TclTypeField *f, Tcl_Obj *v, const ValGuard *up)
{
    if (f->type == NULL) {
	if (v->bytes == NULL && TclHasInternalRep(v, &tclListType)) {
	    /* 17 décembre : une liste sans texte : sa longueur d'abord, pour
	     * ne pas écrire le texte d'une longue valeur (la queue d'une liste
	     * chaînée) qu'on comparerait à "fin" */
	    Tcl_Size nv, nl;

	    if (Tcl_ListObjLength(NULL, v, &nv) == TCL_OK
		    && Tcl_ListObjLength(NULL, f->literal, &nl) == TCL_OK
		    && nv != nl) {
		return 0;
	    }
	}
	return strcmp(Tcl_GetString(f->literal), Tcl_GetString(v)) == 0;
    }
    return TclTypeValidateG(NULL, f->type, v, -1, NULL, up) == TCL_OK;
}

/* Variante d'une partie rangée (annotée, ou déduite de son contenu), ou -1. */
int
TclTypeSumCurrent(const TclType *tp, Tcl_Obj *part)
{
    TclType *ownTp = NULL;
    int own = -1, got = -1;

    if (tp == NULL || tp->kind != TCLT_SUM || part == NULL) {
	return -1;
    }
    if (TclAnnotInfo(part, NULL, &ownTp, &own, NULL) == 1 && ownTp == tp) {
	return own;
    }
    if (TclTypeValidateG(NULL, tp, TCL_ANNOT_CONTENT(part), -1, &got, NULL)
	    != TCL_OK) {
	return -1;
    }
    return got;
}

/*
 * Somme : le contenu seul (sans balise) redonne-t-il la variante v ? Non
 * quand plusieurs variantes également strictes l'acceptent, ou quand une
 * balise a choisi une variante moins stricte que celle qu'on déduirait.
 * Une partie de liste ou de produit garde alors son annotation.
 */
int
TclTypeSumNeedsTag(const TclType *tp, Tcl_Obj *content, int v)
{
    int got = -1;

    if (tp == NULL || tp->kind != TCLT_SUM || v < 0
	    || (tp->binTag != NULL && tp->binTag[0] == '=') || TclSumTagged(tp)) {
	return 0;			/* v16w : la valeur dit sa variante */
    }
    if (TclTypeValidateG(NULL, tp, TCL_ANNOT_CONTENT(content), -1, &got, NULL)
	    != TCL_OK) {
	return 1;
    }
    return got != v;
}

/*
 * v16w : la valeur V d'une somme balisée (",") écrit sa variante. Une
 * variante littérale : V est le littéral. Une variante typée : V est la
 * liste {nom charge}. TclSumDecode rend la variante (et la charge, empruntée
 * à V, NULL pour un littéral), ou -1 si V n'a pas cette forme.
 */
int
TclSumDecode(const TclType *tp, Tcl_Obj *v, Tcl_Obj **payloadPtr)
{
    Tcl_Size i, n, len;
    Tcl_Obj **ev;
    const char *str, *nm;

    if (payloadPtr != NULL) {
	*payloadPtr = NULL;
    }
    v = TCL_ANNOT_CONTENT(v);
    str = Tcl_GetStringFromObj(v, &len);
    for (i = 0; i < tp->nfields; i++) {
	if (tp->fields[i].type == NULL && tp->fields[i].literal != NULL
		&& strcmp(Tcl_GetString(tp->fields[i].literal), str) == 0) {
	    return (int) i;
	}
    }
    if (len == 0 || TclListObjGetElements(NULL, v, &n, &ev) != TCL_OK
	    || n != 2) {
	return -1;
    }
    nm = Tcl_GetString(ev[0]);
    for (i = 0; i < tp->nfields; i++) {
	if (tp->fields[i].type != NULL && tp->fields[i].name != NULL
		&& strcmp(Tcl_GetString(tp->fields[i].name), nm) == 0) {
	    if (payloadPtr != NULL) {
		*payloadPtr = ev[1];
	    }
	    return (int) i;
	}
    }
    return -1;
}

/* La valeur V (neuve, refcount 0) de la variante v d'une somme balisée, de
 * charge payload (ignorée pour un littéral). */
Tcl_Obj *
TclSumMake(const TclType *tp, int v, Tcl_Obj *payload)
{
    Tcl_Obj *pair[2];

    if (tp->fields[v].type == NULL) {
	return Tcl_DuplicateObj(tp->fields[v].literal);
    }
    pair[0] = tp->fields[v].name;
    pair[1] = (payload != NULL) ? payload : Tcl_NewObj();
    return Tcl_NewListObj(2, pair);
}

/* Le message d'une valeur qui n'est pas de la forme d'une somme balisée. */
void
TclTypeSumFormError(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *value)
{
    Tcl_Size i;
    Tcl_Obj *n0 = NULL;

    if (interp == NULL) {
	return;
    }
    /* l'exemple : la première variante qui accepterait cette valeur */
    for (i = 0; i < tp->nfields && n0 == NULL; i++) {
	if (tp->fields[i].type != NULL && tp->fields[i].name != NULL
		&& TclTypeValidate(NULL, tp->fields[i].type, value, -1, NULL)
		== TCL_OK) {
	    n0 = tp->fields[i].name;
	}
    }
    for (i = 0; i < tp->nfields && n0 == NULL; i++) {
	if (tp->fields[i].type != NULL) {
	    n0 = tp->fields[i].name;
	}
    }
    if (n0 != NULL) {
	Tcl_Obj *pair[2], *ex, *one, *vc;

	/* une copie : value peut n'avoir aucune référence, et les listes la
	 * libéreraient en partant */
	vc = Tcl_DuplicateObj(value);
	pair[0] = n0;
	pair[1] = vc;
	ex = Tcl_NewListObj(2, pair);
	one = Tcl_NewListObj(1, &vc);
	Tcl_IncrRefCount(ex);
	Tcl_IncrRefCount(one);
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("value \"%s\" names no variant "
		"of the sum %s: a value of a sum is the name of its variant, "
		"then its value, as {%s}, or {/%s}%s",
		Tcl_GetString(value), tp->name, Tcl_GetString(ex),
		Tcl_GetString(n0), Tcl_GetString(one)));
	Tcl_DecrRefCount(ex);
	Tcl_DecrRefCount(one);
    } else {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("value \"%s\" matches no "
		"variant of %s", Tcl_GetString(value), tp->name));
    }
    Tcl_SetErrorCode(interp, "TCL", "TYPE", "SUM", (char *) NULL);
}

/*
 * Champ idx d'un produit dont le type est une somme S($champ) : la variante
 * est celle dont le NOM est la valeur du champ frère `champ` (un champ déjà
 * lu ou déjà donné). vals : les valeurs des champs (NULL : pas encore
 * connue). Rend l'indice de la variante, ou -1 (pas de sélecteur, champ
 * frère inconnu, ou valeur qui ne nomme aucune variante : la validation
 * dira alors ce qui ne va pas).
 */
int
TclTypeTagVariantFrom(const TclType *prod, Tcl_Size idx, Tcl_Obj *const *vals,
	Tcl_Size nvals)
{
    const TclType *ft;
    Tcl_Size j, v;
    const char *tv;
    Tcl_WideInt wt, wv;
    int tIsInt;

    if (prod == NULL || prod->kind != TCLT_PRODUCT || idx < 0
	    || idx >= prod->nfields) {
	return -1;
    }
    ft = prod->fields[idx].type;
    if (ft == NULL || ft->kind != TCLT_SUM || ft->binTag == NULL
	    || ft->binTag[0] == '=') {
	return -1;
    }
    j = TclTypeFieldIndex(prod, ft->binTag);
    if (j < 0 || j >= nvals || vals[j] == NULL) {
	return -1;
    }
    tv = Tcl_GetString(TCL_ANNOT_CONTENT(vals[j]));
    tIsInt = (Tcl_GetWideIntFromObj(NULL, TCL_ANNOT_CONTENT(vals[j]), &wt)
	    == TCL_OK);
    for (v = 0; v < ft->nfields; v++) {
	Tcl_Obj *name = ft->fields[v].name;

	if (name == NULL) {
	    continue;
	}
	if (strcmp(Tcl_GetString(name), tv) == 0) {
	    return (int) v;
	}
	if (tIsInt && Tcl_GetWideIntFromObj(NULL, name, &wv) == TCL_OK
		&& wv == wt) {
	    return (int) v;		/* 0x04 et 4 nomment la même variante */
	}
    }
    return -1;
}

int
TclTypeTagVariant(const TclType *prod, Tcl_Size idx, Tcl_Obj *content)
{
    Tcl_Obj **elems;
    Tcl_Size n;

    if (prod == NULL || prod->kind != TCLT_PRODUCT || content == NULL
	    || Tcl_ListObjGetElements(NULL, content, &n, &elems) != TCL_OK) {
	return -1;
    }
    return TclTypeTagVariantFrom(prod, idx, elems, n);
}

/* Termination : un type récursif doit avoir une valeur finie (§4). */
/* --------------------------------------------------------------------
 * Valeurs par défaut des clés manquantes : dict(x?=0, y?=0).int
 *
 * Elles sont validées à la DÉFINITION du type (tclTypeParse.c), donc ici
 * il n'y a rien à revalider. Le remplissage traverse les collections, les
 * produits et la variante courante d'une somme, mais seulement quand le type
 * contient un défaut quelque part (NeedsFill).
 * -------------------------------------------------------------------- */

static int
NeedsFillS(const TclType *tp, const TclType **stack, int depth)
{
    Tcl_Size i;
    int k;

    if (depth >= 64) {
	return 0;
    }
    for (k = 0; k < depth; k++) {
	if (stack[k] == tp) {
	    return 0;			/* type récursif : déjà en cours d'examen */
	}
    }
    stack[depth] = tp;
    switch (tp->kind) {
    case TCLT_VAR:
	return 1;			/* les noms sont à canoniser */
    case TCLT_DICT:
	if (tp->keyed) {
	    return 1;		/* au moins pour remettre les clés dans l'ordre */
	}
	return NeedsFillS(tp->elem, stack, depth + 1);
    case TCLT_LIST:
	return NeedsFillS(tp->elem, stack, depth + 1);
    case TCLT_PRODUCT:
	for (i = 0; i < tp->nfields; i++) {
	    if (NeedsFillS(tp->fields[i].type, stack, depth + 1)) {
		return 1;
	    }
	}
	return 0;
    case TCLT_SUM:
	for (i = 0; i < tp->nfields; i++) {
	    if (tp->fields[i].type != NULL
		    && NeedsFillS(tp->fields[i].type, stack, depth + 1)) {
		return 1;
	    }
	}
	return 0;
    default:
	return 0;
    }
}

static int
NeedsFill(const TclType *tp, int depth)
{
    const TclType *stack[64];

    (void) depth;
    return NeedsFillS(tp, stack, 0);
}

/*
 * Lie la valeur d'un champ var à sa variable : nom canonique, contrôles de
 * type. obj est modifié en place.
 */

static int
BindVar(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *obj)
{
    Tcl_Obj *canon;
    TclType *vt;
    const char *c;

    if (TclVarRefCanon(interp, obj, &canon) != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(canon);
    c = Tcl_GetString(canon);
    vt = TclVarRefType(interp, c);
    if (tp->varTyped && vt == NULL) {
	ERR(interp, "VAR", "variable \"%s\" must be a typed variable "
		"(declared with set {type}name ...)", c);
	Tcl_DecrRefCount(canon);
	return TCL_ERROR;
    }
    if (vt != NULL && !TclTypeIncludes(vt, tp->elem)) {
	ERR(interp, "VAR", "variable \"%s\" has type %s, which is not "
		"included in %s", c, vt->name, tp->elem->name);
	Tcl_DecrRefCount(canon);
	return TCL_ERROR;
    }
    Tcl_SetStringObj(obj, c, TCL_AUTO_LENGTH);
    Tcl_DecrRefCount(canon);
    return TCL_OK;
}

/* obj est un objet PRIVÉ, déjà valide pour tp ; il est modifié en place.
 * variant (>= 0) désigne la variante courante quand tp est une somme. */
static int
FillDefaults(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *obj,
	int variant, int depth)
{
    Tcl_Size i, n;
    Tcl_Obj *copy, *e;

    if (depth > 2000 || !NeedsFill(tp, 0)) {
	return TCL_OK;
    }
    if (tp->kind == TCLT_SUM && TclIsAnnotated(obj)
	    && TclAnnotIsSettled(obj)) {
	/* v17z : un élément d'une somme déjà typé (il garde sa variante) a
	 * été complété en entrant ; le refaire ici le réécrirait en texte
	 * (BindVar), et sa variante serait perdue */
	TclType *ot = NULL;

	if (TclAnnotInfo(obj, NULL, &ot, NULL, NULL) == 1 && ot == tp) {
	    return TCL_OK;
	}
    }
    switch (tp->kind) {
    case TCLT_VAR:
	return BindVar(interp, tp, obj);
    case TCLT_DICT: {
	TclObjVec keys = {NULL, 0, 0}, vals = {NULL, 0, 0};
	int rc = TCL_ERROR;

	/* 1. les valeurs présentes, si leur type contient des défauts */
	if (NeedsFill(tp->elem, 0)) {
	    Tcl_DictSearch search;
	    Tcl_Obj *k, *v;
	    int done;

	    if (Tcl_DictObjFirst(interp, obj, &search, &k, &v, &done)
		    != TCL_OK) {
		return TCL_ERROR;
	    }
	    for (; !done; Tcl_DictObjNext(&search, &k, &v, &done)) {
		copy = Tcl_DuplicateObj(v);
		if (FillDefaults(interp, tp->elem, copy, -1, depth + 1)
			!= TCL_OK) {
		    TclDiscard(copy);
		    Tcl_DictObjDone(&search);
		    goto dictDone;
		}
		TclVecAdd(&keys, k);
		TclVecAdd(&vals, copy);
	    }
	    Tcl_DictObjDone(&search);
	    for (i = 0; i < keys.n; i++) {
		if (Tcl_DictObjPut(interp, obj, keys.v[i], vals.v[i])
			!= TCL_OK) {
		    goto dictDone;
		}
	    }
	}
	/* 2. les clés manquantes qui ont un défaut, dans l'ordre écrit */
	for (i = 0; i < tp->nkeys; i++) {
	    Tcl_Obj *got = NULL;

	    if (tp->keys[i].defval == NULL && tp->keys[i].defcmd == NULL) {
		continue;
	    }
	    if (Tcl_DictObjGet(NULL, obj, tp->keys[i].name, &got) != TCL_OK) {
		goto dictDone;
	    }
	    if (got == NULL && tp->keys[i].defcmd != NULL) {
		/* défaut calculé : le script tourne à chaque construction */
		char what[200];

		snprintf(what, sizeof(what), "key \"%s\" of %s",
			Tcl_GetString(tp->keys[i].name), tp->name);
		if (TclTypeRunDefault(interp, what, tp->keys[i].defcmd, &copy)
			!= TCL_OK) {
		    goto dictDone;
		}
		Tcl_IncrRefCount(copy);
		if (TclTypeValidate(interp, tp->elem, copy, -1, NULL) != TCL_OK
			|| FillDefaults(interp, tp->elem, copy, -1, depth + 1)
			!= TCL_OK
			|| Tcl_DictObjPut(interp, obj, tp->keys[i].name, copy)
			!= TCL_OK) {
		    Tcl_DecrRefCount(copy);
		    goto dictDone;
		}
		Tcl_DecrRefCount(copy);
	    } else if (got == NULL) {
		copy = Tcl_DuplicateObj(tp->keys[i].defval);
		if (FillDefaults(interp, tp->elem, copy, -1, depth + 1)
			!= TCL_OK
			|| Tcl_DictObjPut(interp, obj, tp->keys[i].name, copy)
			!= TCL_OK) {
		    TclDiscard(copy);
		    goto dictDone;
		}
	    }
	}
	/* 3. ordre canonique : celui de la DÉFINITION du type. Toutes les
	 * clés présentes sont admises (validé), donc aucune n'est perdue. */
	if (tp->keyed) {
	    TclObjVec ordered = {NULL, 0, 0};
	    Tcl_Size cur;
	    int ok = 0;

	    for (i = 0; i < tp->nkeys; i++) {
		Tcl_Obj *got = NULL;

		if (Tcl_DictObjGet(NULL, obj, tp->keys[i].name, &got) != TCL_OK) {
		    TclVecFree(&ordered);
		    goto dictDone;
		}
		if (got != NULL) {
		    TclVecAdd(&ordered, tp->keys[i].name);
		    TclVecAdd(&ordered, got);
		}
	    }
	    ok = (Tcl_ListObjLength(interp, obj, &cur) == TCL_OK)
		    && (Tcl_ListObjReplace(interp, obj, 0, cur, ordered.n,
			    ordered.v) == TCL_OK);
	    TclVecFree(&ordered);
	    if (!ok) {
		goto dictDone;
	    }
	}
	rc = TCL_OK;
      dictDone:
	TclVecFree(&keys);
	TclVecFree(&vals);
	return rc;
    }
    case TCLT_LIST:
	if (Tcl_ListObjLength(interp, obj, &n) != TCL_OK) {
	    return TCL_ERROR;
	}
	for (i = 0; i < n; i++) {
	    if (Tcl_ListObjIndex(interp, obj, i, &e) != TCL_OK) {
		return TCL_ERROR;
	    }
	    copy = Tcl_DuplicateObj(e);
	    if (FillDefaults(interp, tp->elem, copy, -1, depth + 1) != TCL_OK
		    || Tcl_ListObjReplace(interp, obj, i, 1, 1, &copy)
		    != TCL_OK) {
		TclDiscard(copy);
		return TCL_ERROR;
	    }
	}
	return TCL_OK;
    case TCLT_PRODUCT:
	for (i = 0; i < tp->nfields; i++) {
	    if (!NeedsFill(tp->fields[i].type, 0)) {
		continue;
	    }
	    if (Tcl_ListObjIndex(interp, obj, i, &e) != TCL_OK) {
		return TCL_ERROR;
	    }
	    copy = Tcl_DuplicateObj(e);
	    if (FillDefaults(interp, tp->fields[i].type, copy, -1, depth + 1)
		    != TCL_OK
		    || Tcl_ListObjReplace(interp, obj, i, 1, 1, &copy)
		    != TCL_OK) {
		TclDiscard(copy);
		return TCL_ERROR;
	    }
	}
	return TCL_OK;
    case TCLT_SUM:
	if (variant < 0) {
	    TclTypeValidate(NULL, tp, obj, -1, &variant);
	}
	if (variant >= 0 && variant < tp->nfields
		&& tp->fields[variant].type != NULL && TclSumTagged(tp)) {
	    /* v16w : la charge, deuxième élément de "v charge" (une valeur
	     * déjà typée est complète) */
	    Tcl_Obj *pl = NULL, *plc;

	    if (TclIsAnnotated(obj)
		    || Tcl_ListObjIndex(NULL, obj, 1, &pl) != TCL_OK
		    || pl == NULL) {
		return TCL_OK;
	    }
	    plc = Tcl_DuplicateObj(pl);
	    Tcl_IncrRefCount(plc);
	    if (FillDefaults(interp, tp->fields[variant].type, plc, -1,
		    depth + 1) != TCL_OK) {
		Tcl_DecrRefCount(plc);
		return TCL_ERROR;
	    }
	    if (strcmp(Tcl_GetString(plc), Tcl_GetString(pl)) != 0) {
		Tcl_ListObjReplace(NULL, obj, 1, 1, 1, &plc);
	    }
	    Tcl_DecrRefCount(plc);
	    return TCL_OK;
	}
	if (variant >= 0 && variant < tp->nfields
		&& tp->fields[variant].type != NULL) {
	    return FillDefaults(interp, tp->fields[variant].type, obj, -1,
		    depth + 1);
	}
	return TCL_OK;
    default:
	return TCL_OK;
    }
}

int
TclTypeComplete(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *content,
	int variantHint, int *variantOut)
{
    int variant = -1;

    /* 13 décembre : une expression écrite en texte devient un arbre */
    if (TclExprTreeNormalize(interp, tp, content) != TCL_OK) {
	return TCL_ERROR;
    }
    /* 13 décembre : un verbe : qualifié, son espèce constatée (la
     * variante) ; une valeur déjà typée verb garde la sienne */
    if (TclTypeIsVerb(tp) && !TclIsAnnotated(content)) {
	int sp = (variantHint >= 0 && tp->kind == TCLT_SUM) ? variantHint : -1;

	if (TclVerbNormalize(interp, tp, content, &sp) != TCL_OK) {
	    return TCL_ERROR;
	}
	tp = TclTypeSumRoot(tp);
	variantHint = sp;
    }
    if (variantHint >= 0 && variantHint < tp->nfields
	    && tp->kind == TCLT_SUM && !TclSumTagged(tp)) {
	/*
	 * v17z : une variante désignée (étiquette {/v}, type S.v) : la valeur
	 * est sa charge, complétée et normalisée dans le type de la variante ;
	 * la variante reste en métadonnée (variantOut).
	 */
	const TclTypeField *f = &tp->fields[variantHint];

	if (f->type == NULL) {
	    if (strcmp(Tcl_GetString(content), Tcl_GetString(f->literal))
		    != 0 && Tcl_GetCharLength(content) > 0) {
		ERR(interp, "SUM", "variant %s of %s takes no value, got \"%s\"",
			Tcl_GetString(f->literal), tp->name,
			Tcl_GetString(content));
		return TCL_ERROR;
	    }
	    Tcl_SetStringObj(content, Tcl_GetString(f->literal), -1);
	} else {
	    /* (v18b : une valeur de cette somme, annotée : sa charge) */
	    TclType *ct = NULL;
	    Tcl_Obj *pl = content;

	    if (TclAnnotInfo(content, &pl, &ct, NULL, NULL) != 1
		    || ct == NULL || TclTypeSumRoot(ct) != TclTypeSumRoot(tp)) {
		pl = content;
	    }
	    if (TclTypeComplete(interp, f->type, pl, -1, NULL) != TCL_OK) {
		return TCL_ERROR;
	    }
	}
	if (variantOut != NULL) {
	    *variantOut = variantHint;
	}
	return TCL_OK;
    }
    if (variantHint >= 0 && variantHint < tp->nfields && TclSumTagged(tp)) {
	/*
	 * v16w : une variante désignée (étiquette {/v}, type S.v) avec sa
	 * charge : la charge est complétée dans son type, puis content (privé)
	 * devient la valeur de la somme, "v charge".
	 */
	const TclTypeField *f = &tp->fields[variantHint];

	if (f->type == NULL) {
	    if (strcmp(Tcl_GetString(content), Tcl_GetString(f->literal))
		    != 0 && Tcl_GetCharLength(content) > 0) {
		ERR(interp, "SUM", "variant %s of %s takes no value, got \"%s\"",
			Tcl_GetString(f->literal), tp->name,
			Tcl_GetString(content));
		return TCL_ERROR;
	    }
	    Tcl_SetStringObj(content, Tcl_GetString(f->literal), -1);
	} else {
	    Tcl_Obj *pl = Tcl_DuplicateObj(content), *pair[2];

	    Tcl_IncrRefCount(pl);
	    if (TclTypeComplete(interp, f->type, pl, -1, NULL) != TCL_OK) {
		Tcl_DecrRefCount(pl);
		return TCL_ERROR;
	    }
	    pair[0] = f->name;
	    pair[1] = pl;
	    Tcl_SetListObj(content, 2, pair);
	    Tcl_DecrRefCount(pl);
	}
	if (variantOut != NULL) {
	    *variantOut = variantHint;
	}
	return TCL_OK;
    }
    if (variantHint <= -2 && TclSumTagged(tp)) {
	variantHint = -1;		/* la valeur dit sa variante */
    }
    if (TclTypeValidate(interp, tp, content, variantHint, &variant)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    if (variantOut != NULL) {
	*variantOut = variant;
    }
    if (tp->kind == TCLT_SUM && !TclSumTagged(tp) && variant >= 0
	    && variant < tp->nfields && tp->fields[variant].type != NULL) {
	/* v17z : variante déduite : la charge normalisée dans son type
	 * (v18b : une valeur de cette somme, annotée : sa charge) */
	TclType *ct = NULL;
	Tcl_Obj *pl = content;

	if (TclAnnotInfo(content, &pl, &ct, NULL, NULL) != 1 || ct == NULL
		|| TclTypeSumRoot(ct) != TclTypeSumRoot(tp)) {
	    pl = content;
	}
	return TclTypeComplete(interp, tp->fields[variant].type, pl, -1,
		NULL);
    }
    return FillDefaults(interp, tp, content, variant, 0);
}

/*
 * Ordre canonique des variantes : une variante plus spécifique passe avant
 * toute variante plus générale (§4), QUEL QUE SOIT l'ordre d'écriture.
 *
 * L'inclusion est un ordre PARTIEL : un tri par échanges adjacents ne
 * convient pas (une variante incomparable entre deux variantes comparables
 * bloquerait l'échange). On fait un tri topologique stable : on place à
 * chaque tour la première variante restante dont aucune autre variante
 * restante n'est strictement plus spécifique.
 */

void
TclTypeSortVariants(TclTypeField *f, Tcl_Size n)
{
    TclTypeField *out = (TclTypeField *) Tcl_Alloc(n * sizeof(*out));
    int *used = (int *) Tcl_Alloc(n * sizeof(int));
    Tcl_Size k, i, j;

    memset(used, 0, n * sizeof(int));
    for (k = 0; k < n; k++) {
	for (i = 0; i < n; i++) {
	    int blocked = 0;

	    if (used[i]) {
		continue;
	    }
	    for (j = 0; j < n && !blocked; j++) {
		blocked = (j != i && !used[j]
			&& TclTypeVariantIncludes(&f[j], &f[i])
			&& !TclTypeVariantIncludes(&f[i], &f[j]));
	    }
	    if (!blocked) {
		break;
	    }
	}
	if (i == n) {		/* garde-fou : cycle, normalement impossible */
	    for (i = 0; used[i]; i++) {
		/* premier restant */
	    }
	}
	out[k] = f[i];
	used[i] = 1;
    }
    memcpy(f, out, n * sizeof(*out));
    Tcl_Free(out);
    Tcl_Free(used);
}

/*
 * v16w : une union ("|") doit être disjointe : sa valeur est la charge
 * seule, et l'alternative se calcule à partir d'elle. NULL si elle l'est,
 * sinon un message (refcount 0).
 */
static Tcl_Obj *SumOverlapsEx(const TclType *tp, int canonical);

static Tcl_Obj *
UnionOverlap(const TclType *tp)
{
    Tcl_Obj *ov = SumOverlapsEx(tp, 1), *p0, *va, *vb, *msg = NULL;
    Tcl_Size nov = 0;

    Tcl_IncrRefCount(ov);
    Tcl_ListObjLength(NULL, ov, &nov);
    if (nov > 0) {
	Tcl_ListObjIndex(NULL, ov, 0, &p0);
	Tcl_ListObjIndex(NULL, p0, 0, &va);
	Tcl_ListObjIndex(NULL, p0, 1, &vb);
	msg = Tcl_ObjPrintf("union: alternatives %s and %s can take the same "
		"value, so the value could not tell which one it is; a union "
		"must be disjoint. Write a sum with \",\" to tag the "
		"alternatives", Tcl_GetString(va), Tcl_GetString(vb));
    }
    Tcl_DecrRefCount(ov);
    return msg;
}

TclType *
TclTypesFinishSum(Tcl_Interp *interp, TypeData *d, const char *selfName,
	TclTypeKind kind, TclTypeField *fields, Tcl_Size n, TclType *into,
	int isUnion)
{
    Tcl_DString ds;
    Tcl_HashEntry *hPtr;
    Tcl_Size i;
    int isNew;
    TclType *tp;

    (void) selfName;			/* v18a : plus de conflit nom/type */
    if (TclTypeDuplicateName(fields, n)) {
	ERR(interp, "SYNTAX", "duplicate %s name in %s",
		kind == TCLT_SUM ? "variant" : "field",
		kind == TCLT_SUM ? "sum" : "product");
	goto fail;
    }
    if (kind == TCLT_SUM) {
	/* v18a : un nom de variante peut aussi être un nom de type : la
	 * variante s'écrit {/v} ou S/v, jamais {v} ni S.v. */
	if (!isUnion) {
	    /* v16w : la valeur d'une somme écrit le nom de sa variante :
	     * une variante typée a un nom */
	    for (i = 0; i < n; i++) {
		if (fields[i].type != NULL && fields[i].name == NULL) {
		    const char *tn = fields[i].type->name;
		    int anon = (strchr(tn, '<') != NULL);

		    ERR(interp, "SYNTAX", "variant %d of the sum has no name: "
			    "a label or a path chooses a variant by its name; "
			    "name it (%s%s%sname), or write a union with \"|\" "
			    "if the value itself tells the alternatives apart",
			    (int) i + 1, anon ? "{...}" : "{", anon ? "" : tn,
			    anon ? "" : "}");
		    goto fail;
		}
	    }
	}
	TclTypeSortVariants(fields, n);
    } else {
	isUnion = 0;
    }

    if (into != NULL) {
	into->kind = kind;
	into->fields = fields;
	into->nfields = n;
	if (kind == TCLT_SUM) {
	    Tcl_Obj *msg;

	    into->sumMode = isUnion ? TCLT_SUM_UNION : TCLT_SUM_TAGGED;
	    if (isUnion && (msg = UnionOverlap(into)) != NULL) {
		if (interp != NULL) {
		    Tcl_SetObjResult(interp, msg);
		    Tcl_SetErrorCode(interp, "TCL", "TYPE", "UNION",
			    (char *) NULL);
		} else {
		    Tcl_IncrRefCount(msg);
		Tcl_DecrRefCount(msg);
		}
		into->fields = NULL;
		into->nfields = 0;
		goto fail;
	    }
	}
	return into;
    }

    Tcl_DStringInit(&ds);
    Tcl_DStringAppend(&ds, kind == TCLT_PRODUCT ? "prod<"
	    : isUnion ? "union<" : "sum<", TCL_AUTO_LENGTH);
    for (i = 0; i < n; i++) {
	if (fields[i].name != NULL) {
	    Tcl_DStringAppend(&ds, Tcl_GetString(fields[i].name),
		    TCL_AUTO_LENGTH);
	}
	Tcl_DStringAppend(&ds, ":", 1);
	if (fields[i].type != NULL) {
	    Tcl_DStringAppend(&ds, fields[i].type->name, TCL_AUTO_LENGTH);
	} else {
	    Tcl_DStringAppend(&ds, "\"", 1);
	    Tcl_DStringAppend(&ds, Tcl_GetString(fields[i].literal),
		    TCL_AUTO_LENGTH);
	    Tcl_DStringAppend(&ds, "\"", 1);
	}
	if (fields[i].defval != NULL) {
	    Tcl_DStringAppend(&ds, "=\"", 2);
	    Tcl_DStringAppend(&ds, Tcl_GetString(fields[i].defval),
		    TCL_AUTO_LENGTH);
	    Tcl_DStringAppend(&ds, "\"", 1);
	}
	if (fields[i].defcmd != NULL) {
	    Tcl_DStringAppend(&ds, "=[", 2);
	    Tcl_DStringAppend(&ds, Tcl_GetString(fields[i].defcmd),
		    TCL_AUTO_LENGTH);
	    Tcl_DStringAppend(&ds, "]", 1);
	}
	Tcl_DStringAppend(&ds, ";", 1);
    }
    Tcl_DStringAppend(&ds, ">", 1);
    hPtr = Tcl_CreateHashEntry(&d->canon, Tcl_DStringValue(&ds), &isNew);
    if (!isNew) {
	TclTypesFreeFields(fields, n);
	tp = (TclType *) Tcl_GetHashValue(hPtr);
    } else {
	tp = TclTypeNewType(d, kind, Tcl_DStringValue(&ds));
	tp->fields = fields;
	tp->nfields = n;
	tp->sumMode = isUnion ? TCLT_SUM_UNION : TCLT_SUM_TAGGED;
	Tcl_SetHashValue(hPtr, tp);
    }
    Tcl_DStringFree(&ds);
    if (isUnion) {
	Tcl_Obj *msg = UnionOverlap(tp);

	if (msg != NULL) {
	    /* le type reste interné (inaccessible), l'erreur revient à
	     * chaque analyse */
	    if (interp != NULL) {
		Tcl_SetObjResult(interp, msg);
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "UNION", (char *) NULL);
	    } else {
		Tcl_IncrRefCount(msg);
		Tcl_DecrRefCount(msg);
	    }
	    return NULL;
	}
    }
    return tp;

  fail:
    TclTypesFreeFields(fields, n);
    return NULL;
}

/* v17z : l'indice du littéral NAME d'une somme, ou -1 */
Tcl_Size
TclTypeSumLiteralIndex(const TclType *tp, Tcl_Obj *name)
{
    Tcl_Size i;

    for (i = 0; i < tp->nfields; i++) {
	if (tp->fields[i].type == NULL && tp->fields[i].literal != NULL
		&& strcmp(Tcl_GetString(tp->fields[i].literal),
		Tcl_GetString(name)) == 0) {
	    return i;
	}
    }
    return -1;
}

/*
 * v16m : deux types peuvent-ils accepter une même valeur ? Réponse prudente :
 * 1 dans le doute (string, any, var, profondeur dépassée). Avec EIAS, un
 * scalaire est une liste d'un élément, la liste vide est un dict vide, et une
 * liste extensible accepte la liste vide.
 */
static const TclType *
OverlapBase(const TclType *t)
{
    while (t != NULL && t->under != NULL
	    && (t->kind == TCLT_INT || t->kind == TCLT_DOUBLE
		|| t->kind == TCLT_STRING)) {
	t = t->under;
    }
    return t;
}

static int
SumLiteralFits(const TclType *t, Tcl_Obj *lit)
{
    return TclTypeValidate(NULL, t, lit, -1, NULL) == TCL_OK;
}

int
TclTypeMayOverlap(const TclType *a, const TclType *b, int depth)
{
    Tcl_Size i;

    a = OverlapBase(a);
    b = OverlapBase(b);
    if (depth > 8 || a == NULL || b == NULL || a == b
	    || TclTypeIsAny(a) || TclTypeIsAny(b)) {
	return 1;
    }
    if (a->kind != TCLT_SUM && b->kind == TCLT_SUM) {
	const TclType *x = a;

	a = b;
	b = x;
    }
    if (a->kind == TCLT_SUM) {
	for (i = 0; i < a->nfields; i++) {
	    const TclTypeField *f = &a->fields[i];

	    if (f->type == NULL) {
		if (f->literal != NULL && SumLiteralFits(b, f->literal)) {
		    return 1;
		}
	    } else if (TclTypeMayOverlap(f->type, b, depth + 1)) {
		return 1;
	    }
	}
	return 0;
    }
    if (a->kind == TCLT_STRING || b->kind == TCLT_STRING
	    || a->kind == TCLT_VAR || b->kind == TCLT_VAR) {
	return 1;
    }
    /* Mettre le scalaire, puis le dict, en premier. */
    if ((b->kind == TCLT_INT || b->kind == TCLT_DOUBLE)
	    && a->kind != TCLT_INT && a->kind != TCLT_DOUBLE) {
	const TclType *x = a;

	a = b;
	b = x;
    }
    if (a->kind == TCLT_INT || a->kind == TCLT_DOUBLE) {
	switch (b->kind) {
	case TCLT_INT:
	case TCLT_DOUBLE:
	    return 1;
	case TCLT_LIST:
	    return (b->arity < 0 || b->arity == 1)
		    && TclTypeMayOverlap(a, b->elem, depth + 1);
	case TCLT_PRODUCT:
	    return b->nfields == 1
		    && TclTypeMayOverlap(a, b->fields[0].type, depth + 1);
	default:
	    return 0;			/* un dict a un nombre pair de mots */
	}
    }
    if (b->kind == TCLT_DICT && a->kind != TCLT_DICT) {
	const TclType *x = a;

	a = b;
	b = x;
    }
    if (a->kind == TCLT_DICT) {
	switch (b->kind) {
	case TCLT_DICT:
	    return 1;			/* le dict vide, au moins */
	case TCLT_LIST:
	    return b->arity < 0 || b->arity % 2 == 0;
	case TCLT_PRODUCT:
	    return b->nfields % 2 == 0;
	default:
	    return 1;
	}
    }
    if (a->kind == TCLT_PRODUCT && b->kind == TCLT_LIST) {
	const TclType *x = a;

	a = b;
	b = x;
    }
    if (a->kind == TCLT_LIST && b->kind == TCLT_LIST) {
	if (a->arity < 0 || b->arity < 0) {
	    if (a->arity <= 0 || b->arity <= 0) {
		return 1;		/* la liste vide */
	    }
	} else if (a->arity != b->arity) {
	    return 0;
	} else if (a->arity == 0) {
	    return 1;
	}
	return TclTypeMayOverlap(a->elem, b->elem, depth + 1);
    }
    if (a->kind == TCLT_LIST && b->kind == TCLT_PRODUCT) {
	if (a->arity >= 0 && a->arity != b->nfields) {
	    return 0;
	}
	if (b->nfields == 0) {
	    return 1;
	}
	for (i = 0; i < b->nfields; i++) {
	    if (!TclTypeMayOverlap(a->elem, b->fields[i].type, depth + 1)) {
		return 0;
	    }
	}
	return 1;
    }
    if (a->kind == TCLT_PRODUCT && b->kind == TCLT_PRODUCT) {
	if (a->nfields != b->nfields) {
	    return 0;
	}
	for (i = 0; i < a->nfields; i++) {
	    if (!TclTypeMayOverlap(a->fields[i].type, b->fields[i].type, depth + 1)) {
		return 0;
	    }
	}
	return 1;
    }
    return 1;
}

/*
 * v17b : deux types dont les FORMES CANONIQUES ne se rencontrent jamais, même
 * si l'un accepte des écritures de l'autre : un entier canonique n'a que des
 * chiffres (16), un double canonique a toujours « . », « e » ou est Inf (2.0,
 * 1e+23) — Tcl_PrintDouble l'assure, et la normalisation à la construction
 * (v17a) fait que toute valeur rangée est canonique. Une union {int}i |
 * {double}d est donc disjointe sur ses valeurs ; une écriture non canonique
 * (0x10, que les deux acceptent) va à la plus stricte (int), puis prend sa
 * forme canonique (16).
 */
int
TclTypeCanonDisjoint(const TclType *a, const TclType *b)
{
    if (a == NULL || b == NULL) {
	return 0;
    }
    if (a->metaMask != 0 && b->metaMask != 0) {
	return (a->metaMask & b->metaMask) == 0;	/* v17e : méta-types */
    }
    if ((a->kind == TCLT_INT && a->bitWidth == 0 && b->kind == TCLT_DOUBLE)
	    || (b->kind == TCLT_INT && b->bitWidth == 0
		    && a->kind == TCLT_DOUBLE)) {
	return 1;
    }
    return 0;
}

static Tcl_Obj *SumOverlapsEx(const TclType *tp, int canonical);

/* Les paires de variantes de la somme tp qui peuvent accepter une même
 * valeur : {{a b} {a c} ...}, vide si la somme est disjointe. Pour une union
 * (v17b), jugé sur les formes canoniques. */
Tcl_Obj *
TclTypeSumOverlaps(const TclType *tp)
{
    return SumOverlapsEx(tp, tp->sumMode == TCLT_SUM_UNION);
}

static Tcl_Obj *
SumOverlapsEx(const TclType *tp, int canonical)
{
    Tcl_Obj *res = Tcl_NewListObj(0, NULL);
    Tcl_Size i, j;

    for (i = 0; i < tp->nfields; i++) {
	for (j = i + 1; j < tp->nfields; j++) {
	    const TclTypeField *a = &tp->fields[i], *b = &tp->fields[j];
	    int ov;

	    if (a->type == NULL && b->type == NULL) {
		ov = a->literal != NULL && b->literal != NULL
			&& strcmp(Tcl_GetString(a->literal),
				Tcl_GetString(b->literal)) == 0;
	    } else if (a->type == NULL) {
		ov = a->literal != NULL && SumLiteralFits(b->type, a->literal);
	    } else if (b->type == NULL) {
		ov = b->literal != NULL && SumLiteralFits(a->type, b->literal);
	    } else if (canonical && TclTypeCanonDisjoint(a->type, b->type)) {
		ov = 0;
	    } else {
		ov = TclTypeMayOverlap(a->type, b->type, 0);
	    }
	    if (ov) {
		Tcl_Obj *pair[2];

		/* une variante sans nom : son indice */
		pair[0] = a->name ? a->name : a->literal ? a->literal
			: Tcl_NewWideIntObj(i);
		pair[1] = b->name ? b->name : b->literal ? b->literal
			: Tcl_NewWideIntObj(j);
		Tcl_ListObjAppendElement(NULL, res, Tcl_NewListObj(2, pair));
	    }
	}
    }
    return res;
}

/* Un champ scalaire simple : int, double, string, sans représentation
 * binaire qui borne la valeur. */
static int
QuickScalarOk(const TclType *ft, Tcl_Obj *v)
{
    double d;

    if (ft == NULL || ft->binLink != NULL || ft->pred != NULL) {
	return 0;
    }
    switch (ft->kind) {
    case TCLT_DOUBLE:
	return Tcl_GetDoubleFromObj(NULL, v, &d) == TCL_OK;
    case TCLT_INT:
	return ft->bitWidth == 0 && ft->binKind != TCLBIN_UINT
		&& ft->binKind != TCLBIN_SINT && TclTypeIsIntegerValue(v);
    case TCLT_STRING:
	return ft->binKind == TCLBIN_NONE && !TclIsAnnotated(v);
    default:
	return 0;
    }
}

/* v16s : un produit de scalaires simples donné par une liste nue d'autant
 * de valeurs que de champs : la valeur typée, ou NULL (cas général : le
 * message d'erreur, les défauts, les cases viennent du chemin ordinaire). */
/* Les valeurs d'une liste nue, champ par champ, pour un produit de
 * scalaires simples : *plainPtr reçoit la liste des contenus (nue, refcount
 * 0 ; la liste elle-même si aucun élément n'est annoté), ou NULL. Un
 * élément déjà typé du type du champ, sans note, est accepté. */
Tcl_Obj *
TclTypeScalarProductPlain(TclType *tp, Tcl_Obj *valueObj)
{
    Tcl_Size n, i;
    Tcl_Obj **ev, *buf[16], **cv = buf, *res;
    int annotated = 0;

    if (tp->kind != TCLT_PRODUCT || tp->compactWanted || tp->binTag != NULL
	    || Tcl_ListObjGetElements(NULL, valueObj, &n, &ev) != TCL_OK
	    || n != tp->nfields || n == 0 || n > 16) {
	return NULL;
    }
    for (i = 0; i < n; i++) {
	const TclType *ft = tp->fields[i].type;
	Tcl_Obj *e = ev[i];

	if (TclIsAnnotated(e)) {
	    TclType *et = NULL;
	    Tcl_Obj *c = NULL;

	    if (TclAnnotInfo(e, &c, &et, NULL, NULL) != 1 || et != ft
		    || c == NULL || !TclAnnotIsSettled(e)
		    || ft->kind == TCLT_SUM) {
		return NULL;		/* v17z : une somme garde sa variante */
	    }
	    e = c;
	    annotated = 1;
	} else if (!QuickScalarOk(ft, e)) {
	    return NULL;
	}
	cv[i] = e;
    }
    res = annotated ? Tcl_NewListObj(n, cv) : valueObj;
    return res;
}

Tcl_Obj *
TclTypeScalarProductQuick(Tcl_Interp *interp, TclType *tp, Tcl_Obj *valueObj)
{
    Tcl_Obj *plain = TclTypeScalarProductPlain(tp, valueObj), *copy;

    if (plain == NULL) {
	return NULL;
    }
    copy = (plain == valueObj) ? Tcl_DuplicateObj(valueObj) : plain;
    return TclNewAnnotatedOwn(copy, TclTypeRefFor(interp, tp, -1));
}

/*
 * 17 décembre : {&}NOM, {&}NOM(chemin), {&}$n (TIP 1, préfixe du parseur,
 * compilé en ::tcl::link MOT). Le mot donne l'adresse de ce que $MOT
 * lirait :
 *
 *   {&}x		le lien vers x (var.T si x est typée, var sinon) ;
 *   {&}A(k)		le lien vers l'élément k d'un tableau ;
 *   {&}P(c.next)	le lien rangé dans le champ next, sans le suivre (les
 *			liens du début du chemin sont suivis, comme $P(c)) ;
 *   {&}P(c.data)	une erreur : aucune variable ne tient cette valeur.
 *
 * Le résultat est une valeur typée var.T : rangée dans un champ lien
 * (set P(c.next) {&}x), elle rattache le champ au lieu d'écrire à travers.
 */
int
TclLinkWord(Tcl_Interp *interp, Tcl_Obj *word, Tcl_Obj **linkPtr)
{
    TypeData *d = TclTypeGetData(interp);
    Tcl_Size len, i, last = -1, depth = 0;
    const char *s = Tcl_GetStringFromObj(word, &len);
    const char *open = (len > 2 && s[len - 1] == ')')
	    ? (const char *) memchr(s, '(', len) : NULL;
    Tcl_Obj *nameObj, *canon, *idxObj, *prefixObj = NULL, *stepObj;
    Tcl_Obj *container, *content, *elem = NULL;
    TclType *vt, *tp, *slotType = NULL;
    int variant = -1;

    if (len == 0) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj(
		"{&} must be followed by a variable name", -1));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "LINK", (char *) NULL);
	return TCL_ERROR;
    }
    if (open == NULL || open == s) {
	/* {&}x : la variable elle-même */
	if (TclVarRefCanon(interp, word, &canon) != TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_IncrRefCount(canon);
	vt = TclVarRefType(interp, Tcl_GetString(canon));
	*linkPtr = TclNewAnnotated(interp,
		vt != NULL ? TclTypesMakeVar(d, vt, 0) : d->tVar, -1, canon);
	Tcl_DecrRefCount(canon);
	return TCL_OK;
    }
    nameObj = Tcl_NewStringObj(s, open - s);
    Tcl_IncrRefCount(nameObj);
    if (TclVarRefCanon(interp, nameObj, &canon) != TCL_OK) {
	Tcl_DecrRefCount(nameObj);
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(canon);
    vt = TclVarRefType(interp, Tcl_GetString(canon));
    Tcl_DecrRefCount(canon);
    if (vt == NULL) {
	/* {&}A(k) : un élément de tableau (ou une variable non typée) */
	Tcl_DecrRefCount(nameObj);
	if (TclVarRefCanon(interp, word, &canon) != TCL_OK) {
	    return TCL_ERROR;
	}
	*linkPtr = TclNewAnnotated(interp, d->tVar, -1, canon);
	return TCL_OK;
    }

    /* {&}P(chemin) : le dernier pas, dans le conteneur lu par le début */
    idxObj = Tcl_NewStringObj(open + 1, len - (open - s) - 2);
    Tcl_IncrRefCount(idxObj);
    {
	Tcl_Size il;
	const char *is = Tcl_GetStringFromObj(idxObj, &il);

	for (i = 0; i < il; i++) {
	    if (is[i] == '(' || is[i] == '[' || is[i] == '<') {
		depth++;
	    } else if (is[i] == ')' || is[i] == ']' || is[i] == '>') {
		depth--;
	    } else if (is[i] == '.' && depth == 0) {
		last = i;
	    }
	}
	stepObj = Tcl_NewStringObj(is + last + 1, il - last - 1);
	if (last > 0) {
	    prefixObj = Tcl_NewStringObj(is, last);
	}
    }
    Tcl_IncrRefCount(stepObj);
    if (strpbrk(Tcl_GetString(stepObj), "()[]<>,:*") != NULL
	    || Tcl_GetString(stepObj)[0] == '\0') {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("{&}%s: the last step must be "
		"a field name, an index or a key", s));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "LINK", (char *) NULL);
	goto error;
    }
    container = Tcl_ObjGetVar2(interp, nameObj, prefixObj, TCL_LEAVE_ERR_MSG);
    if (container == NULL) {
	goto error;
    }
    if (TclAnnotInfo(container, &content, &tp, &variant, NULL) != 1) {
	goto notLink;
    }
    if (tp->kind == TCLT_SUM) {
	Tcl_Obj *pl = NULL;

	if (TclSumTagged(tp)) {
	    variant = TclSumDecode(tp, content, &pl);
	    if (pl != NULL) {
		content = pl;
	    }
	}
	if (variant < 0 || variant >= (int) tp->nfields
		|| tp->fields[variant].type == NULL) {
	    goto notLink;
	}
	tp = tp->fields[variant].type;
    }
    if (tp->kind == TCLT_PRODUCT) {
	Tcl_Size fi = TclTypeFieldIndex(tp, Tcl_GetString(stepObj));

	if (fi >= 0 && Tcl_ListObjIndex(NULL, content, fi, &elem) == TCL_OK) {
	    slotType = tp->fields[fi].type;
	}
    } else if (tp->kind == TCLT_LIST) {
	Tcl_Size n, k;

	if (Tcl_ListObjLength(NULL, content, &n) == TCL_OK
		&& Tcl_GetIntForIndex(NULL, stepObj, n - 1, &k) == TCL_OK
		&& k >= 0 && k < n) {
	    Tcl_ListObjIndex(NULL, content, k, &elem);
	    slotType = tp->elem;
	}
    } else if (tp->kind == TCLT_DICT) {
	if (Tcl_DictObjGet(NULL, content, stepObj, &elem) == TCL_OK
		&& elem != NULL) {
	    slotType = tp->elem;
	}
    }
    if (elem == NULL || slotType == NULL || slotType->kind != TCLT_VAR) {
      notLink:
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("{&}%s: \"%s\" is not a link: "
		"no variable holds this value", s, Tcl_GetString(stepObj)));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "LINK", (char *) NULL);
	goto error;
    }
    *linkPtr = TclNewAnnotated(interp, slotType, -1, elem);
    Tcl_DecrRefCount(nameObj);
    Tcl_DecrRefCount(idxObj);
    Tcl_DecrRefCount(stepObj);
    if (prefixObj != NULL) {
	Tcl_DecrRefCount(prefixObj);
    }
    return TCL_OK;

  error:
    Tcl_DecrRefCount(nameObj);
    Tcl_DecrRefCount(idxObj);
    Tcl_DecrRefCount(stepObj);
    if (prefixObj != NULL) {
	Tcl_DecrRefCount(prefixObj);
    }
    return TCL_ERROR;
}
