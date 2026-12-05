/*
 * tclTypeFamily.c --
 *
 *	Cast et conversions : règles de famille (« type convert »), conversions
 *	entre variantes, cast immédiat et implicite ; l'entrée des bibliothèques
 *	externes (TclTypesRegisterOps). TIP « Types ».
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
 * Cast et conversions (§5, §7)
 * -------------------------------------------------------------------- */

static Tcl_Obj *
TruncateToInt(Tcl_Interp *interp, Tcl_Obj *v)
{
    void *clientData;
    int type;
    double dbl;
    mp_int big;

    if (Tcl_GetNumberFromObj(interp, v, &clientData, &type) != TCL_OK) {
	return NULL;
    }
    switch (type) {
    case TCL_NUMBER_INT:
    case TCL_NUMBER_BIG:
	return Tcl_DuplicateObj(v);
    case TCL_NUMBER_DOUBLE:
	dbl = *(const double *) clientData;
	if (isnan(dbl) || isinf(dbl)) {
	    break;
	}
	dbl = trunc(dbl);		/* vers zéro : -1.9 donne -1 */
	if (fabs(dbl) < 9.0e18) {
	    return Tcl_NewWideIntObj((Tcl_WideInt) dbl);
	}
	if (Tcl_InitBignumFromDouble(interp, dbl, &big) != TCL_OK) {
	    return NULL;
	}
	return Tcl_NewBignumObj(&big);
    default:
	break;
    }
    ERR(interp, "CAST", "can't convert \"%s\" to an integer",
	    Tcl_GetString(v));
    return NULL;
}

static Tcl_Obj *
ApplyConvert(Tcl_Interp *interp, Tcl_Obj *lambda, Tcl_Obj *content)
{
    Tcl_Obj *argv[3];
    Tcl_Obj *res;
    int i, rc;

    argv[0] = Tcl_NewStringObj("apply", 5);
    argv[1] = lambda;
    argv[2] = content;
    for (i = 0; i < 3; i++) {
	Tcl_IncrRefCount(argv[i]);
    }
    rc = Tcl_EvalObjv(interp, 3, argv, 0);
    for (i = 0; i < 3; i++) {
	Tcl_DecrRefCount(argv[i]);
    }
    if (rc != TCL_OK) {
	return NULL;
    }
    res = Tcl_DuplicateObj(Tcl_GetObjResult(interp));
    return res;
}

/* --------------------------------------------------------------------
 * Règles de famille : type convert grandeur grandeur {{x de vers} ...}
 * -------------------------------------------------------------------- */

/* Le premier type de la chaîne de bases qui appartient à une famille. */
static TclType *
FamilyOf(TclType *tp)
{
    int depth;

    for (depth = 0; tp != NULL && depth < 64; tp = tp->under, depth++) {
	if (tp->family != NULL) {
	    return tp;
	}
    }
    return NULL;
}

/* Même famille et mêmes paramètres : la même instance (couple et energie
 * sur grandeur(M.L2.T-2)) ; ce n'est pas un changement d'unité. */
static int
SameInstance(TclType *a, TclType *b)
{
    return a->family == b->family && strcmp(Tcl_GetString(a->familyArgs),
	    Tcl_GetString(b->familyArgs)) == 0;
}

/*
 * Les paramètres de l'instance fi, comme valeur du produit anonyme de sa
 * famille : {string}dim, {double}f = 1.0 donne {{string}dim; {double}f}.
 * Un paramètre {type}T ou {cmd}c est un champ string (son nom canonique) ;
 * les autres gardent leur type s'il est int, double ou string.
 */
static Tcl_Obj *
FamilyParams(Tcl_Interp *interp, TclType *fi)
{
    TypeGeneric *g = fi->family;
    Tcl_Obj *copy, *res;
    int variant = -1;
    Tcl_Size i;

    if (g->paramsType == NULL) {
	Tcl_DString ds;

	Tcl_DStringInit(&ds);
	Tcl_DStringAppend(&ds, "{", 1);
	for (i = 0; i < g->nparams; i++) {
	    const TypeParam *pp = &g->params[i];
	    const char *tn = "string";

	    if (!pp->isType && !pp->isCmd && pp->type != NULL
		    && pp->type->reserved && (strcmp(pp->type->name, "int") == 0
		    || strcmp(pp->type->name, "double") == 0)) {
		tn = pp->type->name;
	    }
	    Tcl_DStringAppend(&ds, i > 0 ? "; {" : "{", TCL_AUTO_LENGTH);
	    Tcl_DStringAppend(&ds, tn, TCL_AUTO_LENGTH);
	    Tcl_DStringAppend(&ds, "}", 1);
	    Tcl_DStringAppend(&ds, Tcl_GetString(pp->name), TCL_AUTO_LENGTH);
	}
	Tcl_DStringAppend(&ds, "}", 1);
	g->paramsType = TclTypeParse(interp, Tcl_DStringValue(&ds),
		Tcl_DStringLength(&ds));
	Tcl_DStringFree(&ds);
	if (g->paramsType == NULL) {
	    return NULL;
	}
    }
    copy = Tcl_DuplicateObj(fi->familyArgs);
    Tcl_IncrRefCount(copy);
    if (TclTypeComplete(interp, g->paramsType, copy, -1, &variant)
	    != TCL_OK) {
	Tcl_DecrRefCount(copy);
	return NULL;
    }
    res = TclNewAnnotated(interp, g->paramsType, variant, copy);
    Tcl_DecrRefCount(copy);
    return res;
}

/*
 * Appelle la règle : apply lambda contenu ?de? ?vers?. Rend TCL_OK
 * (*resPtr, objet neuf), TCL_CONTINUE (« règle non applicable ») ou
 * TCL_ERROR.
 */
static int
ApplyFamily(Tcl_Interp *interp, Tcl_Obj *lambda, Tcl_Obj *content,
	TclType *fi, TclType *ti, Tcl_Obj **resPtr)
{
    Tcl_Obj *argv[5];
    int argc = 0, i, rc;

    argv[argc++] = Tcl_NewStringObj("apply", 5);
    argv[argc++] = lambda;
    argv[argc++] = content;
    if (fi != NULL) {
	if ((argv[argc] = FamilyParams(interp, fi)) == NULL) {
	    TclDiscard(argv[0]);
	    return TCL_ERROR;
	}
	argc++;
    }
    if (ti != NULL) {
	if ((argv[argc] = FamilyParams(interp, ti)) == NULL) {
	    for (i = 3; i < argc; i++) {
		TclDiscard(argv[i]);
	    }
	    TclDiscard(argv[0]);
	    return TCL_ERROR;
	}
	argc++;
    }
    for (i = 0; i < argc; i++) {
	Tcl_IncrRefCount(argv[i]);
    }
    rc = Tcl_EvalObjv(interp, argc, argv, 0);
    for (i = 0; i < argc; i++) {
	Tcl_DecrRefCount(argv[i]);
    }
    if (rc == TCL_OK) {
	*resPtr = Tcl_DuplicateObj(Tcl_GetObjResult(interp));
	return TCL_OK;
    }
    if (rc == TCL_CONTINUE) {
	Tcl_ResetResult(interp);
	return TCL_CONTINUE;
    }
    return TCL_ERROR;
}

/*
 * v17d : le lecteur d'une valeur NUE (ou seulement notée) pour tp, le même
 * pour set, type cast et les arguments (étape 4 de PISTES-any-string § 6) :
 *
 *   - tp nominal, avec une règle depuis son type sous-jacent (type convert
 *     string Jour) : c'est sa validation ; lecture native comme le
 *     sous-jacent, puis la règle, puis la lecture native de tp ;
 *   - sinon la lecture native de tp ; si elle échoue et qu'une règle depuis
 *     la valeur nue existe (type convert any T, ou string T : toute valeur
 *     se lit en chaîne), la règle, puis la lecture native.
 *
 * content est privé (modifiable). Une règle qui relit une valeur nue du
 * même type n'est pas rappelée (pas de récursion).
 */
#define BARE_RULE_DEPTH 16
static const TclType *bareRuleStack[BARE_RULE_DEPTH];
static int bareRuleTop = 0;		/* (un interpréteur, un thread) */

Tcl_Obj *
TclTypeFindRule(TypeData *d, const char *from, const char *to)
{
    char key[512];
    Tcl_HashEntry *hPtr;

    if (d->converts.numEntries == 0) {
	return NULL;			/* aucune règle : pas de clé à former */
    }
    snprintf(key, sizeof(key), "%s\1%s", from, to);
    hPtr = Tcl_FindHashEntry(&d->converts, key);
    return hPtr != NULL ? (Tcl_Obj *) Tcl_GetHashValue(hPtr) : NULL;
}

static int
ApplyBareRule(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *rule,
	Tcl_Obj *content)
{
    Tcl_Obj *res;
    Tcl_Size len;
    const char *s;

    if (bareRuleTop >= BARE_RULE_DEPTH) {
	ERR(interp, "CAST", "type convert rules nested too deeply for %s",
		tp->name);
	return TCL_ERROR;
    }
    {
	/* la règle reçoit une copie : content reste à nous seuls */
	Tcl_Obj *arg = Tcl_DuplicateObj(content);

	Tcl_IncrRefCount(arg);
	bareRuleStack[bareRuleTop++] = tp;
	res = ApplyConvert(interp, rule, arg);
	bareRuleTop--;
	Tcl_DecrRefCount(arg);
    }
    if (res == NULL) {
	return TCL_ERROR;
    }
    if (TclIsAnnotated(res)) {
	Tcl_Obj *c = TCL_ANNOT_CONTENT(res);

	s = Tcl_GetStringFromObj(c, &len);
    } else {
	s = Tcl_GetStringFromObj(res, &len);
    }
    Tcl_SetStringObj(content, s, len);
    TclDiscard(res);
    return TCL_OK;
}

/*
 * 23/11 : le registre des spécialisations. Une déclaration fait monter la
 * génération : chaque type refait son choix à son prochain usage (les types
 * déjà définis profitent d'une bibliothèque chargée après eux).
 */
int
TclTypesRegisterOps(Tcl_Interp *interp, const TclTypeSpec *spec)
{
    TypeData *d = TclTypeGetData(interp);

    if (d == NULL || spec == NULL || spec->match == NULL
	    || spec->ops == NULL || spec->version != TCL_TYPE_OPS_VERSION
	    || spec->ops->version != TCL_TYPE_OPS_VERSION) {
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("type ops \"%s\": "
		    "version %d expected", (spec && spec->name) ? spec->name
		    : "?", TCL_TYPE_OPS_VERSION));
	}
	return TCL_ERROR;
    }
    if (d->nSpecs == d->capSpecs) {
	d->capSpecs = d->capSpecs ? 2 * d->capSpecs : 8;
	d->specs = (TclTypeSpec *) Tcl_Realloc(d->specs,
		d->capSpecs * sizeof(TclTypeSpec));
    }
    d->specs[d->nSpecs++] = *spec;
    d->opsGen++;
    return TCL_OK;
}

/*
 * Mode de contrôle (variable d'environnement TCL_TYPE_OPS) : "off", aucune
 * spécialisation ; "check", la spécialisation ET le chemin général, comparés
 * (texte et type) ; un écart est écrit sur stderr et le résultat général
 * l'emporte. Lu une fois.
 */
int
TclTypeOpsMode(void)
{
    static int mode = -1;

    if (mode < 0) {
	const char *e = getenv("TCL_TYPE_OPS");

	mode = (e == NULL) ? TCL_TYPE_OPS_ON : strcmp(e, "off") == 0
		? TCL_TYPE_OPS_OFF : strcmp(e, "check") == 0
		? TCL_TYPE_OPS_CHECK : TCL_TYPE_OPS_ON;
    }
    return mode;
}

/* Compare la valeur d'une spécialisation (OPS) à celle du chemin général
 * (GEN) ; 1 si égales. */
int
TclTypeOpsSame(const char *where, Tcl_Obj *ops, Tcl_Obj *gen)
{
    TclType *t1 = NULL, *t2 = NULL;
    int same;

    if (ops == NULL || gen == NULL) {
	same = (ops == gen);
    } else {
	TclAnnotInfo(ops, NULL, &t1, NULL, NULL);
	TclAnnotInfo(gen, NULL, &t2, NULL, NULL);
	same = (t1 == t2) && strcmp(Tcl_GetString(ops), Tcl_GetString(gen)) == 0;
    }
    if (!same) {
	fprintf(stderr, "type ops %s : \"%s\" (%s) au lieu de \"%s\" (%s)\n",
		where, ops ? Tcl_GetString(ops) : "NULL", t1 ? t1->name : "-",
		gen ? Tcl_GetString(gen) : "NULL", t2 ? t2->name : "-");
    }
    return same;
}

const TclTypeOps *
TclTypeOpsOf(const TclType *tp)
{
    TypeData *d;
    TclType *t = (TclType *) tp;
    Tcl_Size k;
    int best = 0, found = 0;

    if (tp == NULL || (d = tp->owner) == NULL || d->dead
	    || TclTypeOpsMode() == TCL_TYPE_OPS_OFF) {
	return NULL;
    }
    if (t->opsGen == d->opsGen) {
	return t->ops;
    }
    t->ops = NULL;
    for (k = 0; k < d->nSpecs; k++) {
	const TclTypeSpec *sp = &d->specs[k];

	if ((!found || sp->priority > best)
		&& sp->match(d->interp, tp, sp->clientData)) {
	    t->ops = sp->ops;
	    best = sp->priority;
	    found = 1;
	}
    }
    t->opsGen = d->opsGen;
    return t->ops;
}

/*
 * 23/11 : l'entrée des bibliothèques externes (version simplifiée, TIP 764).
 * Une extension la trouve par Tcl_GetAssocData(interp, "tclTypesOps", NULL)
 * (tclTypesOps.h) : la déclaration des spécialisations, la lecture d'un
 * type (opaque) et la fabrication d'une valeur typée.
 */
static int ExtKind(const TclType *tp) { return (int) tp->kind; }
static const char *ExtName(const TclType *tp) { return tp->name; }
static const TclType *ExtElem(const TclType *tp) { return tp->elem; }
static Tcl_Size ExtNFields(const TclType *tp)
{
    return tp->kind == TCLT_PRODUCT ? tp->nfields : 0;
}
static const char *ExtFieldName(const TclType *tp, Tcl_Size f)
{
    return (f >= 0 && f < ExtNFields(tp) && tp->fields[f].name)
	    ? Tcl_GetString(tp->fields[f].name) : NULL;
}
static const TclType *ExtFieldType(const TclType *tp, Tcl_Size f)
{
    return (f >= 0 && f < ExtNFields(tp)) ? tp->fields[f].type : NULL;
}
static Tcl_Obj *ExtWrap(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *c)
{
    (void) interp;
    return TclAnnotWrapType(c, tp);
}

const TclTypesOpsApi tclTypeTypesOpsApi = {
    TCL_TYPE_OPS_VERSION,
    TclTypesRegisterOps,
    ExtKind, ExtName, ExtElem, ExtNFields, ExtFieldName, ExtFieldType,
    ExtWrap
};

const char *
TclTypeOpsName(const TclType *tp)
{
    const TclTypeOps *ops = TclTypeOpsOf(tp);

    return (ops != NULL && ops->name != NULL) ? ops->name : NULL;
}

/* 23/11 : une règle type convert s'applique-t-elle à une valeur nue de
 * type tp (any T, string T, ou la validation d'un nominal) ? */
int
TclTypeHasBareRule(Tcl_Interp *interp, const TclType *tp)
{
    TypeData *d;

    if (interp == NULL || tp == NULL) {
	return 0;
    }
    d = TclTypeGetData(interp);
    if (d->converts.numEntries == 0) {
	return 0;
    }
    return (tp->nominal && tp->under != NULL
	    && TclTypeFindRule(d, tp->under->name, tp->name) != NULL)
	    || TclTypeFindRule(d, "any", tp->name) != NULL
	    || TclTypeFindRule(d, "string", tp->name) != NULL;
}

int
TclTypeCompleteBare(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *content,
	int variantHint, int *variantOut)
{
    TypeData *d;
    Tcl_Obj *rule;
    int i, rc;
    Tcl_InterpState st;

    if (interp == NULL || tp == NULL || TclTypeIsAny(tp)) {
	return TclTypeComplete(interp, tp, content, variantHint, variantOut);
    }
    for (i = 0; i < bareRuleTop; i++) {
	if (bareRuleStack[i] == tp) {
	    return TclTypeComplete(interp, tp, content, variantHint,
		    variantOut);	/* déjà dans sa règle */
	}
    }
    d = TclTypeGetData(interp);
    if (tp->nominal && tp->under != NULL
	    && (rule = TclTypeFindRule(d, tp->under->name, tp->name)) != NULL) {
	/* la validation du nominal */
	if (TclTypeComplete(interp, tp->under, content, -1, NULL) != TCL_OK
		|| ApplyBareRule(interp, tp, rule, content) != TCL_OK) {
	    return TCL_ERROR;
	}
	return TclTypeComplete(interp, tp, content, variantHint, variantOut);
    }
    rule = TclTypeFindRule(d, "any", tp->name);
    if (rule == NULL) {
	rule = TclTypeFindRule(d, "string", tp->name);
    }
    if (rule == NULL) {
	return TclTypeComplete(interp, tp, content, variantHint, variantOut);
    }
    st = Tcl_SaveInterpState(interp, TCL_OK);
    rc = TclTypeComplete(interp, tp, content, variantHint, variantOut);
    if (rc == TCL_OK) {
	Tcl_DiscardInterpState(st);
	return TCL_OK;
    }
    Tcl_RestoreInterpState(interp, st);
    if (ApplyBareRule(interp, tp, rule, content) != TCL_OK) {
	return TCL_ERROR;		/* le message de la règle */
    }
    return TclTypeComplete(interp, tp, content, variantHint, variantOut);
}

/*
 * Cast de "src" (valeur typée, ou chaîne ordinaire) vers "target".
 * Ordre : même type ; conversion déclarée ; nominal <-> sous-jacent ;
 * conversions intégrées entre int, double et string ; variante d'une
 * somme ; sinon erreur. Ne modifie jamais src.
 */
static int IntDoubleExact(Tcl_Obj *content, double dbl);
static int TypeCastEx(Tcl_Interp *interp, Tcl_Obj *src, TclType *target,
	int implicit, Tcl_Obj **resultPtr);

int
TclTypeCast(Tcl_Interp *interp, Tcl_Obj *src, TclType *target,
	Tcl_Obj **resultPtr)
{
    return TypeCastEx(interp, src, target, 0, resultPtr);
}

/*
 * v17d : la résolution implicite d'une valeur TYPÉE (set, contrat,
 * argument d'une procédure) : le même type, l'élargissement
 * (TclTypeEnters : int -> double, Celsius -> double), la lecture d'une
 * union, la variante d'une somme qui a exactement son type. Les règles
 * (type convert) et les conversions intégrées (troncature, nominal <-
 * base, lecture d'un produit en liste) restent explicites : type cast,
 * {T}$x (ANNOTATIONS § 5.6). TCL_CONTINUE, sans message, quand rien ne
 * s'applique.
 */
int
TclTypeCastImplicit(Tcl_Interp *interp, Tcl_Obj *src, TclType *target,
	Tcl_Obj **resultPtr)
{
    return TypeCastEx(interp, src, target, 1, resultPtr);
}

/*
 * v18h : une annotation reçue par un constructeur, sur une valeur typée
 * d'un autre type : ce que TclTypeCastImplicit accepte, plus les
 * conversions intégrées qui ne changent pas la chaîne (un nominal reçoit
 * sa base, une liste structurelle devient un nominal de liste, une valeur
 * se lit comme chaîne). Jamais une règle (type convert), jamais une
 * troncature : TCL_CONTINUE, à l'appelant de dire type cast.
 */
int
TclTypeCastAnnot(Tcl_Interp *interp, Tcl_Obj *src, TclType *target,
	Tcl_Obj **resultPtr)
{
    int rc = TypeCastEx(interp, src, target, 1, resultPtr);

    if (rc != TCL_CONTINUE) {
	return rc;
    }
    return TypeCastEx(interp, src, target, 2, resultPtr);
}

static int
TypeCastEx(Tcl_Interp *interp, Tcl_Obj *src, TclType *target, int implicit,
	Tcl_Obj **resultPtr)
{
    TypeData *d = TclTypeGetData(interp);
    Tcl_Obj *content, *res = NULL;
    TclType *from = NULL;
    int variant = -1, outVariant = -1, kind;
    Tcl_HashEntry *hPtr;
    char key[256];
    Tcl_Size i;
    int annot = 0;

    if (implicit == 2) {
	annot = 1;			/* v18h : TclTypeCastAnnot */
	implicit = 0;
    }

    if (TclTypeIsAny(target)) {
	/* v17e : any, un méta-type : la valeur telle quelle, si son état y
	 * est (l'identité) */
	if (TclTypeMetaCheck(interp, target, src) != TCL_OK) {
	    return TCL_ERROR;
	}
	*resultPtr = src;
	return TCL_OK;
    }
    kind = TclAnnotInfo(src, &content, &from, &variant, NULL);
    if (kind == 2) {
	ERR(interp, "CAST", "cannot cast an unresolved annotation");
	return TCL_ERROR;
    }
    if (kind == 0) {
	content = src;
    }
    if (from == target) {
	*resultPtr = src;
	return TCL_OK;
    }
    if (from != NULL && from->variantOf != NULL
	    && from->variantOf == target) {
	/* v18b : S/v vers S : la même valeur, de variante v */
	*resultPtr = TclNewAnnotated(interp, target, (int) from->variantIdx,
		content);
	return TCL_OK;
    }
    if (target->variantOf != NULL && from != NULL && variant >= 0
	    && (from == target->variantOf
		|| from->variantOf == target->variantOf)) {
	/*
	 * v18b : une valeur de S vers S/v. Sa variante est v : elle y est
	 * (la charge restreinte se vérifie). Une autre : un cast écrit passe
	 * par la règle (type convert S/a S/v) ; implicite, c'est une erreur.
	 */
	TclType *root = target->variantOf;
	int vi = (int) target->variantIdx;
	Tcl_Obj *c = NULL;

	if (variant == vi) {
	    if (target->fields[vi].type != root->fields[vi].type
		    && TclTypeValidate(interp, target, content, vi, NULL)
		    != TCL_OK) {
		return TCL_ERROR;
	    }
	    *resultPtr = TclNewAnnotated(interp, target, vi, content);
	    return TCL_OK;
	}
	if (implicit) {
	    ERR(interp, "VARIANT", "value \"%s\" is %s/%s, not %s",
		    Tcl_GetString(content), root->name,
		    TclTypeMemberName(root, variant), target->name);
	    return TCL_ERROR;
	}
	if (TclTypeVariantConvert(interp, root, variant, content, vi, &c)
		!= TCL_OK) {
	    return TCL_ERROR;
	}
	*resultPtr = TclNewAnnotated(interp, target, vi, c);
	TclDiscard(c);
	return TCL_OK;
    }
    if (from != NULL && from->kind == TCLT_SUM && !TclSumTagged(from)
	    && target->kind != TCLT_SUM && variant >= 0
	    && variant < from->nfields && from->fields[variant].type != NULL
	    && (target->kind != TCLT_STRING
		|| from->fields[variant].type->kind == TCLT_STRING)) {
	/*
	 * v17z : une somme se lit comme le type de sa variante (la
	 * projection) : le cast part de la charge, dans ce type.
	 */
	TclType *vt = from->fields[variant].type;
	Tcl_Obj *tmp;
	int rc;

	if (vt == target) {
	    *resultPtr = TclNewAnnotated(interp, vt, -1, content);
	    return (*resultPtr != NULL) ? TCL_OK : TCL_ERROR;
	}
	tmp = TclNewAnnotated(interp, vt, -1, content);
	if (tmp == NULL) {
	    return TCL_ERROR;
	}
	Tcl_IncrRefCount(tmp);
	rc = TypeCastEx(interp, tmp, target, annot ? 2 : implicit,
		resultPtr);
	if (rc == TCL_OK && *resultPtr == tmp) {
	    tmp->refCount--;		/* (rendu : la référence passe) */
	} else {
	    Tcl_DecrRefCount(tmp);
	}
	return rc;
    }
    if (from != NULL && TclTypeFamily(from) == TclTypeFamily(target)) {
	/*
	 * 24/11 : deux formes d'un même type (type def T DEF {-compact}F).
	 * Implicite : une forme entre dans sa base telle quelle (la
	 * disposition ne change rien pour Tcl) ; vers une forme, il faut un
	 * cast écrit (un contrat de disposition, pour le C). Écrit : la
	 * disposition change (cases <-> objets), les valeurs sont revérifiées.
	 */
	if (implicit) {
	    if (target == TclTypeFamily(target)) {
		*resultPtr = src;
		return TCL_OK;
	    }
	    return TCL_CONTINUE;
	}
	if (TclIsCompact(content) && !target->compactWanted) {
	    Tcl_Obj **ev;
	    Tcl_Size n;

	    if (TclListObjGetElements(interp, content, &n, &ev) != TCL_OK) {
		return TCL_ERROR;
	    }
	    res = Tcl_NewListObj(n, ev);	/* en objets */
	} else {
	    res = Tcl_DuplicateObj(content);
	}
	goto validate;
    }
    if (implicit && from != NULL && TclTypeEnters(target, from)) {
	implicit = 0;			/* élargissement : sans perte */
    }
    if (from != NULL && !TclTypeEnters(target, from)
	    && ((target->pred != NULL && target->predBase != NULL
	    && TclTypeEnters(target->predBase, from))
	    || (target->kind == TCLT_LIST && from->kind == TCLT_LIST
	    && target->elem != NULL && from->elem != NULL
	    && target->elem->pred != NULL && target->elem->predBase != NULL
	    && TclTypeEnters(target->elem->predBase, from->elem)))) {
	/*
	 * v18g : un T entre dans T((prédicat)) sans cast, le prédicat
	 * vérifié (le visa), comme pour set {T}x (TclTypedConformHint) :
	 * un argument et type cast suivent la même règle.
	 */
	res = Tcl_DuplicateObj(content);
	goto validate;
    }
    /*
     * Variante d'une somme dont le type est exactement celui de la source :
     * une valeur qui convient déjà n'est jamais convertie (v17d : avant
     * les règles).
     */
    if (target->kind == TCLT_SUM && from != NULL) {
	int found = -1, again = -1;

	for (i = 0; i < target->nfields; i++) {
	    if (target->fields[i].type == from) {
		if (found < 0) {
		    found = (int) i;
		} else if (again < 0) {
		    again = (int) i;
		}
	    }
	}
	if (found >= 0 && again >= 0 && TclSumStrict(target)) {
	    ERR(interp, "AMBIGUOUS", "a value of type %s fits variants %s and "
		    "%s of %s: write {/%s}value", from->name,
		    Tcl_GetString(target->fields[found].name),
		    Tcl_GetString(target->fields[again].name), target->name,
		    Tcl_GetString(target->fields[found].name));
	    return TCL_ERROR;
	}
	if (found >= 0) {
	    res = Tcl_DuplicateObj(content);
	    outVariant = found;
	    goto validate;
	}
    }
    if (implicit) {
	return TCL_CONTINUE;		/* v17d : les règles restent explicites */
    }
    if (annot) {
	if (from != NULL && TclTypeFamily(from) == TclTypeFamily(target)
		&& from != target) {
	    return TCL_CONTINUE;	/* deux formes : un cast écrit */
	}
    }
    /* Conversion déclarée par "type convert" (v18h : jamais pour une
     * annotation). */
    if (from != NULL && !annot) {
	snprintf(key, sizeof(key), "%s\1%s", from->name, target->name);
	hPtr = Tcl_FindHashEntry(&d->converts, key);
	if (hPtr != NULL) {
	    res = ApplyConvert(interp, (Tcl_Obj *) Tcl_GetHashValue(hPtr),
		    content);
	    goto validate;
	}
    }
    /* Nominal <-> une de ses bases (toute la chaîne) : même représentation. */
    if (from != NULL && !implicit) {
	const TclType *b;
	int depth;

	for (b = from, depth = 0; b != NULL && depth < 64; b = b->under,
		depth++) {
	    if (b == target) {
		break;
	    }
	}
	if (b == NULL) {
	    for (b = target, depth = 0; b != NULL && depth < 64;
		    b = b->under, depth++) {
		if (b == from) {
		    break;
		}
	    }
	}
	if (b != NULL) {
	    res = Tcl_DuplicateObj(content);
	    goto validate;
	}
    }
    /*
     * v16w : toute valeur se lit comme une chaîne ordinaire : son texte
     * (un littéral d'énumération, "v 5" d'une somme, un point...).
     */
    if (from != NULL && !implicit && TclTypeIsPlainString(target)) {
	res = Tcl_NewStringObj(Tcl_GetString(content), TCL_AUTO_LENGTH);
	goto validate;
    }
    /*
     * v16w : une union se lit comme le type de son alternative : sa valeur
     * est la charge. (Une somme balisée, jamais : sa variante se lit par
     * son chemin, $t(celsius), pour ne pas perdre ce qu'elle dit.)
     */
    if (from != NULL && from->kind == TCLT_SUM && target->kind != TCLT_SUM
	    && from->sumMode == TCLT_SUM_UNION && from->binTag == NULL) {
	int av = variant;

	if (av < 0) {
	    (void) TclTypeValidate(NULL, from, content, -1, &av);
	}
	if (av >= 0 && av < from->nfields && from->fields[av].type != NULL) {
	    Tcl_Obj *cur = TclNewAnnotated(interp, from->fields[av].type, -1,
		    content);
	    int crc;

	    Tcl_IncrRefCount(cur);
	    crc = TypeCastEx(interp, cur, target, annot ? 2 : implicit,
		    resultPtr);
	    if (crc == TCL_OK && *resultPtr == cur) {
		*resultPtr = TclNewAnnotated(interp, from->fields[av].type,
			-1, content);
	    }
	    Tcl_DecrRefCount(cur);
	    return crc;
	}
    }
    /*
     * Produit -> liste ou dict (cast de base de tout produit) : la liste de
     * ses champs, ou le dict nom -> champ. {list} et {dict} rendent les
     * champs nus (texte ordinaire) ; {list.any} et {dict.any} les rendent
     * annotés de leur type ; {list.T}, {list(N).T}, {dict.T} les valident
     * comme T. Pour une somme, on part de la variante active.
     */
    if (from != NULL && !implicit && (target->kind == TCLT_LIST
	    || target->kind == TCLT_DICT)) {
	const TclType *pt = from;
	Tcl_Obj *pc = content, **fv;
	Tcl_Size nf;

	if (TclSumTagged(pt)) {
	    /* v16w : "v charge" se lit comme la liste de ses deux mots */
	    res = Tcl_DuplicateObj(content);
	    goto validate;
	}
	if (pt->kind == TCLT_SUM && variant >= 0 && variant < (int) pt->nfields
		&& pt->fields[variant].type != NULL) {
	    pt = pt->fields[variant].type;
	}
	if (pt->kind == TCLT_PRODUCT
		&& Tcl_ListObjGetElements(NULL, pc, &nf, &fv) == TCL_OK
		&& nf == pt->nfields) {
	    int annotated = (target->elem != NULL && TclTypeIsAny(target->elem));

	    res = (target->kind == TCLT_LIST) ? Tcl_NewListObj(nf, NULL)
		    : Tcl_NewDictObj();
	    for (i = 0; i < nf; i++) {
		TclType *ft = pt->fields[i].type;
		Tcl_Obj *fc = TCL_ANNOT_CONTENT(fv[i]), *e;

		if (annotated && ft != NULL) {
		    int fvar = -1;

		    if (ft->kind == TCLT_SUM) {
			TclType *own = NULL;

			if (TclAnnotInfo(fv[i], NULL, &own, &fvar, NULL) != 1
				|| own != ft) {
			    fvar = -1;
			    (void) TclTypeValidate(NULL, ft, fc, -1, &fvar);
			}
		    }
		    e = TclNewAnnotated(interp, ft, fvar, fc);
		} else {
		    e = Tcl_DuplicateObj(fc);
		}
		if (target->kind == TCLT_LIST) {
		    Tcl_ListObjAppendElement(NULL, res, e);
		} else {
		    Tcl_Obj *k = pt->fields[i].name ? pt->fields[i].name
			    : Tcl_ObjPrintf("%" TCL_SIZE_MODIFIER "d", i);

		    Tcl_DictObjPut(NULL, res, k, e);
		}
	    }
	    goto validate;
	}
    }
    /*
     * Liste -> liste, dict -> dict, quand l'un des deux côtés au moins est
     * structurel (polygone -> list.point, list(4).point, list) : même
     * contenu, revalidé pour la cible. Deux nominaux sans lien restent
     * refusés plus bas. {list} rend les éléments nus ; {list.any} les rend
     * annotés du type d'élément de la source.
     */
    if (from != NULL && !implicit && from->kind == target->kind
	    && (target->kind == TCLT_LIST || target->kind == TCLT_DICT)
	    && !(from->nominal && target->nominal)) {
	Tcl_Obj **ev;
	Tcl_Size ne;
	int annotated = (target->elem != NULL && TclTypeIsAny(target->elem));

	if (target->kind == TCLT_LIST && !annotated
		&& (res = TclCompactCast(target, content)) != NULL) {
	    goto validate;		/* écrit directement en cases */
	}
	if (target->kind == TCLT_LIST
		&& Tcl_ListObjGetElements(NULL, content, &ne, &ev) == TCL_OK) {
	    res = Tcl_NewListObj(ne, NULL);
	    for (i = 0; i < ne; i++) {
		Tcl_Obj *e;

		if (annotated) {
		    e = TclIsAnnotated(ev[i]) || from->elem == NULL
			    || TclTypeIsAny(from->elem)
			    ? Tcl_DuplicateObj(ev[i])
			    : TclNewAnnotated(interp, from->elem, -1, ev[i]);
		} else {
		    e = Tcl_DuplicateObj(TCL_ANNOT_CONTENT(ev[i]));
		}
		Tcl_ListObjAppendElement(NULL, res, e);
	    }
	    goto validate;
	}
	if (target->kind == TCLT_DICT) {
	    res = Tcl_DuplicateObj(content);
	    goto validate;
	}
    }
    /*
     * Règle de FAMILLE (type convert grandeur grandeur ...), entre deux
     * instances différentes : un changement d'unité. Deux nominaux sur la
     * même instance (couple, energie) ne relèvent pas de la règle.
     */
    if (from != NULL) {
	TclType *fi = FamilyOf(from), *ti = FamilyOf(target);

	if ((fi != NULL || ti != NULL)
		&& !(fi != NULL && ti != NULL && SameInstance(fi, ti))) {
	    char fk[3][160], tk[3][160];
	    int nf = 0, nt = 0, a, b, frc;
	    Tcl_DString fkey;

	    if (fi != NULL) {
		snprintf(fk[nf++], sizeof(fk[0]), "@%s", fi->family->name);
	    }
	    snprintf(fk[nf++], sizeof(fk[0]), "%s", from->name);
	    snprintf(fk[nf++], sizeof(fk[0]), "%s",
		    TclTypeGenericOf(from)->name);
	    if (ti != NULL) {
		snprintf(tk[nt++], sizeof(tk[0]), "@%s", ti->family->name);
	    }
	    snprintf(tk[nt++], sizeof(tk[0]), "%s", target->name);
	    snprintf(tk[nt++], sizeof(tk[0]), "%s",
		    TclTypeGenericOf(target)->name);
	    for (a = 0; a < nf; a++) {
		for (b = 0; b < nt; b++) {
		    if (fk[a][0] != '@' && tk[b][0] != '@') {
			continue;	/* pas une règle de famille */
		    }
		    Tcl_DStringInit(&fkey);
		    Tcl_DStringAppend(&fkey, fk[a], TCL_AUTO_LENGTH);
		    Tcl_DStringAppend(&fkey, "\1", 1);
		    Tcl_DStringAppend(&fkey, tk[b], TCL_AUTO_LENGTH);
		    hPtr = Tcl_FindHashEntry(&d->converts,
			    Tcl_DStringValue(&fkey));
		    Tcl_DStringFree(&fkey);
		    if (hPtr == NULL) {
			continue;
		    }
		    frc = ApplyFamily(interp, (Tcl_Obj *) Tcl_GetHashValue(hPtr),
			    content, fk[a][0] == '@' ? fi : NULL,
			    tk[b][0] == '@' ? ti : NULL, &res);
		    if (frc == TCL_OK) {
			goto validate;
		    }
		    if (frc == TCL_ERROR) {
			return TCL_ERROR;
		    }
		}
	    }
	}
    }

    /*
     * Pas de règle spécifique : on se ramène aux types GÉNÉRIQUES. D'abord
     * une conversion déclarée entre eux, puis les conversions intégrées
     * entre scalaires.
     */
    if (from != NULL) {
	const TclType *gf = TclTypeGenericOf(from);
	const TclType *gt = TclTypeGenericOf(target);

	if (gf != from || gt != target) {
	    snprintf(key, sizeof(key), "%s\1%s", gf->name, gt->name);
	    hPtr = Tcl_FindHashEntry(&d->converts, key);
	    if (hPtr != NULL) {
		res = ApplyConvert(interp,
			(Tcl_Obj *) Tcl_GetHashValue(hPtr), content);
		goto validate;
	    }
	}
    }
    if (implicit) {
	return TCL_CONTINUE;		/* rien d'implicite : à l'appelant */
    }
    /*
     * Deux nominaux d'auteur sans lien (mm et kg, mm et px) : seule une
     * conversion déclarée les relie. Les conversions intégrées ne valent
     * que si l'un des deux côtés est structurel (mm -> int, double -> mm).
     */
    if (from != NULL && from->nominal && !from->refine && target->nominal
	    && !target->refine) {
	if (annot) {
	    return TCL_CONTINUE;	/* v18h : l'appelant dit type cast */
	}
	ERR(interp, "CAST", "unknown way to cast the value from %s to %s",
		from->name, target->name);
	return TCL_ERROR;
    }
    /* Conversions intégrées entre scalaires. */
    {
	TclTypeKind fk = (from != NULL) ? from->kind : TCLT_STRING;

	if ((fk == TCLT_INT || fk == TCLT_DOUBLE || fk == TCLT_STRING)
		&& (target->kind == TCLT_INT || target->kind == TCLT_DOUBLE
		    || target->kind == TCLT_STRING)) {
	    if (target->kind == TCLT_INT && fk == TCLT_DOUBLE) {
		res = TruncateToInt(interp, content);
		if (res == NULL) {
		    return TCL_ERROR;
		}
	    } else if (target->kind == TCLT_DOUBLE && fk == TCLT_INT) {
		double dbl;

		if (Tcl_GetDoubleFromObj(interp, content, &dbl) != TCL_OK) {
		    return TCL_ERROR;
		}
		if (!(target->reserved && strcmp(target->name, "inexact") == 0)
			&& !IntDoubleExact(content, dbl)) {
		    /* v17z : exact, ou une erreur ; l'arrondi se demande */
		    ERR(interp, "INEXACT", "the integer %s has no exact double "
			    "(beyond 2^53): to round it, cast it to inexact "
			    "(type cast inexact $n)", Tcl_GetString(content));
		    return TCL_ERROR;
		}
		res = Tcl_NewDoubleObj(dbl);
	    } else if (target->kind == TCLT_STRING) {
		res = Tcl_NewStringObj(Tcl_GetString(content), TCL_AUTO_LENGTH);
	    } else {
		res = Tcl_DuplicateObj(content);	/* INT<-INT, STRING<-... */
	    }
	    goto validate;
	}
    }
    if (from != NULL && TclSumTagged(from) && target->kind != TCLT_SUM) {
	int sv = TclSumDecode(from, content, NULL);

	if (sv >= 0 && from->fields[sv].type != NULL) {
	    /* v16w : la variante se lit par son nom, pas en silence */
	    ERR(interp, "CAST", "a value of the sum %s is not of type %s: it is "
		    "\"%s\" then its value; read that value by its path, as "
		    "$v(%s)", from->name, target->name,
		    Tcl_GetString(from->fields[sv].name),
		    Tcl_GetString(from->fields[sv].name));
	    return TCL_ERROR;
	}
    }
    ERR(interp, "CAST", "unknown way to cast the value from %s to %s",
	    from ? from->name : "string", target->name);
    return TCL_ERROR;

  validate:
    if (res == NULL) {
	return TCL_ERROR;
    }
    if (annot && strcmp(Tcl_GetString(res), Tcl_GetString(content)) != 0) {
	TclDiscard(res);		/* v18h : la chaîne changerait */
	return TCL_CONTINUE;
    }
    if (TclTypeComplete(interp, target, res, outVariant, &variant)
	    != TCL_OK) {
	TclDiscard(res);
	return TCL_ERROR;
    }
    *resultPtr = TclNewAnnotated(interp, target, variant, res);
    TclDiscard(res);
    return TCL_OK;
}

/*
 * D'une variante à une autre de la même somme : le contenu de la variante
 * "from" lu comme variante "to". Dans l'ordre : une règle "type convert
 * S.from S.to" ; refus si les deux variantes ont la même forme (un cast
 * identité dirait qu'un celsius est un fahrenheit) ; sinon le cast
 * ordinaire du type de "from" vers celui de "to". *resPtr : contenu neuf,
 * valide pour "to" (sans annotation).
 */
/* v17z : une valeur de type from (un int) qui entre dans tp (un double, pas
 * inexact) : exacte, ou une erreur. */
int
TclTypeIntToDoubleCheck(Tcl_Interp *interp, const TclType *tp,
	const TclType *from, Tcl_Obj *content)
{
    double dbl;

    if (tp == NULL || from == NULL || tp->kind != TCLT_DOUBLE
	    || from->kind != TCLT_INT
	    || (tp->reserved && strcmp(tp->name, "inexact") == 0)) {
	return TCL_OK;
    }
    content = TCL_ANNOT_CONTENT(content);
    if (Tcl_GetDoubleFromObj(NULL, content, &dbl) != TCL_OK
	    || IntDoubleExact(content, dbl)) {
	return TCL_OK;
    }
    ERR(interp, "INEXACT", "the integer %s has no exact double (beyond "
	    "2^53): to round it, cast it to inexact (type cast inexact $n)",
	    Tcl_GetString(content));
    return TCL_ERROR;
}

/* v17z : le double dbl vaut-il exactement l'entier content ? */
static int
IntDoubleExact(Tcl_Obj *content, double dbl)
{
    void *cd;
    int nt;
    char buf[400];
    Tcl_Obj *big = NULL;
    int same;

    if (fabs(dbl) < 9007199254740992.0) {
	return 1;			/* sous 2^53 : tout entier y est exact */
    }
    if (Tcl_GetNumberFromObj(NULL, content, &cd, &nt) != TCL_OK) {
	return 1;			/* (le message viendra d'ailleurs) */
    }
    if (isinf(dbl) || isnan(dbl)) {
	return 0;
    }
    snprintf(buf, sizeof(buf), "%.0f", dbl);
    if (nt == TCL_NUMBER_INT) {
	char wb[32];

	snprintf(wb, sizeof(wb), "%" TCL_LL_MODIFIER "d",
		(long long) *(Tcl_WideInt *) cd);
	return strcmp(wb, buf) == 0;
    }
    if (nt != TCL_NUMBER_BIG) {
	return 1;
    }
    {
	mp_int bi;

	if (Tcl_GetBignumFromObj(NULL, content, &bi) != TCL_OK) {
	    return 1;
	}
	big = Tcl_NewBignumObj(&bi);
	Tcl_IncrRefCount(big);
	same = (strcmp(Tcl_GetString(big), buf) == 0);
	Tcl_DecrRefCount(big);
	return same;
    }
}

static int
PlainString(const TclType *u)
{
    return u->kind == TCLT_STRING && !u->refine && !u->nominal
	    && u->binKind == TCLBIN_NONE && u->pred == NULL;
}

int
TclTypesTypeIncludes(const TclType *u, const TclType *t, int depth)
{
    Tcl_Size i, j;

    if (u == NULL || t == NULL || depth > 64) {
	return 0;
    }
    if (u == t || TclTypeIsAny(u) || PlainString(u)) {
	return 1;
    }
    if (t->formOf != NULL && t->formOf == u) {
	return 1;			/* une forme de U est un U */
    }
    if (t->kind == TCLT_SUM && u->kind == TCLT_SUM) {
	/* chaque variante de T, sous son nom, dans U, charge incluse ;
	 * chaque littéral de T parmi ceux de U */
	if (u->variantOf != NULL && t->variantOf == NULL) {
	    return 0;			/* v18b : S n'entre pas dans S/v */
	}
	for (i = 0; i < t->nfields; i++) {
	    const TclTypeField *f = &t->fields[i];
	    int found = 0;

	    if (t->variantOf != NULL && i != t->variantIdx) {
		continue;		/* v18b : S/v n'a que v */
	    }
	    for (j = 0; j < u->nfields && !found; j++) {
		const TclTypeField *g = &u->fields[j];

		if (u->variantOf != NULL && j != u->variantIdx) {
		    continue;
		}

		if (f->type == NULL) {
		    found = (g->type == NULL && g->literal != NULL
			    && f->literal != NULL && strcmp(Tcl_GetString(
			    g->literal), Tcl_GetString(f->literal)) == 0);
		} else {
		    found = (g->type != NULL && f->name != NULL
			    && g->name != NULL && strcmp(Tcl_GetString(g->name),
			    Tcl_GetString(f->name)) == 0
			    && TclTypesTypeIncludes(g->type, f->type, depth + 1));
		}
	    }
	    if (!found) {
		return 0;
	    }
	}
	return 1;
    }
    if (t->kind == TCLT_SUM) {
	/* une somme se lit comme sa variante : chacune doit entrer */
	for (i = 0; i < t->nfields; i++) {
	    if (t->fields[i].type != NULL
		    ? !TclTypesTypeIncludes(u, t->fields[i].type, depth + 1)
		    : TclTypeValidate(NULL, u, t->fields[i].literal, -1, NULL)
		    != TCL_OK) {
		return 0;
	    }
	}
	return 1;
    }
    if (u->kind == TCLT_SUM) {
	/* une union : une alternative l'inclut ; une somme : une seule
	 * variante peut prendre ses valeurs (sinon la déduction échoue) */
	int in = 0, other = 0;

	for (i = 0; i < u->nfields; i++) {
	    const TclType *vt = u->fields[i].type;

	    if (vt == NULL) {
		continue;
	    }
	    if (TclTypesTypeIncludes(vt, t, depth + 1)) {
		in++;
	    } else if (TclTypeMayOverlap(vt, t, 0)) {
		other++;
	    }
	}
	if (u->sumMode == TCLT_SUM_UNION) {
	    return in > 0;
	}
	return in == 1 && other == 0;
    }
    /* un prédicat, un nominal, un raffinement : leur base les inclut */
    if (u->pred != NULL) {
	return 0;			/* (U == T : vu plus haut) */
    }
    if (t->pred != NULL && t->predBase != NULL) {
	return TclTypesTypeIncludes(u, t->predBase, depth + 1);
    }
    if (t->nominal && t->under != NULL && !t->refine) {
	return TclTypesTypeIncludes(u, t->under, depth + 1);
    }
    if (u->nominal && !u->refine) {
	return 0;			/* deux nominaux sans lien */
    }
    switch (u->kind) {
    case TCLT_INT:
	return t->kind == TCLT_INT && TclTypeAssignable(u, t);
    case TCLT_DOUBLE:
	if (t->kind == TCLT_INT) {
	    /* exact jusqu'à 53 bits */
	    return (t->binKind == TCLBIN_SINT || t->binKind == TCLBIN_UINT)
		    && t->binSize > 0 && t->binSize * 8 <= 53;
	}
	return t->kind == TCLT_DOUBLE && TclTypeAssignable(u, t);
    case TCLT_LIST:
	if (t->kind != TCLT_LIST) {
	    return 0;
	}
	if (u->arity >= 0 && u->arity != t->arity) {
	    return 0;
	}
	return u->elem == NULL || TclTypesTypeIncludes(u->elem, t->elem, depth + 1);
    case TCLT_DICT:
	return t->kind == TCLT_DICT
		&& TclTypesTypeIncludes(u->key, t->key, depth + 1)
		&& TclTypesTypeIncludes(u->elem, t->elem, depth + 1);
    case TCLT_PRODUCT:
	if (t->kind != TCLT_PRODUCT || t->nfields != u->nfields) {
	    return 0;
	}
	for (i = 0; i < u->nfields; i++) {
	    if ((u->fields[i].name == NULL) != (t->fields[i].name == NULL)
		    || (u->fields[i].name != NULL && strcmp(Tcl_GetString(
		    u->fields[i].name), Tcl_GetString(t->fields[i].name)) != 0)
		    || !TclTypesTypeIncludes(u->fields[i].type, t->fields[i].type,
		    depth + 1)) {
		return 0;
	    }
	}
	return 1;
    case TCLT_VAR:
	return t->kind == TCLT_VAR && u->elem == t->elem
		&& u->varTyped == t->varTyped;
    default:
	return 0;
    }
}

/* v17z : un type, ou T.v (la variante v d'une somme T, comme le rend
 * type get) : la somme T. NULL et un message sinon. */
TclType *
TclTypeParseTypeOrVariant(Tcl_Interp *interp, const char *tt, Tcl_Size tl)
{
    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);
    TclType *tp = (tl > 0) ? TclTypeParse(interp, tt, tl) : NULL;
    const char *dot = NULL, *q;

    if (tp != NULL) {
	Tcl_DiscardInterpState(st);
	return tp;
    }
    for (q = tt; q < tt + tl; q++) {
	if (*q == '/') {
	    dot = q;
	}
    }
    if (dot != NULL && dot > tt) {
	Tcl_InterpState st2 = Tcl_SaveInterpState(interp, TCL_OK);
	TclType *sp = TclTypeParse(interp, tt, dot - tt);

	Tcl_RestoreInterpState(interp, st2);
	if (sp != NULL && sp->kind == TCLT_SUM) {
	    Tcl_Obj *nm = Tcl_NewStringObj(dot + 1, tt + tl - dot - 1);
	    Tcl_Size k;

	    Tcl_IncrRefCount(nm);
	    k = TclTypeFieldIndex(sp, Tcl_GetString(nm));
	    Tcl_DecrRefCount(nm);
	    if (k >= 0) {
		Tcl_DiscardInterpState(st);
		return sp;
	    }
	}
    }
    Tcl_RestoreInterpState(interp, st);
    return (tl > 0) ? TclTypeParse(interp, tt, tl) : NULL;	/* le message */
}

/* v17z : le texte est-il un type ? (sans message) */
int
TclTypeParsesQuietly(Tcl_Interp *interp, const char *tt, Tcl_Size tl)
{
    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);
    int ok = (TclTypeParse(interp, tt, tl) != NULL);

    Tcl_RestoreInterpState(interp, st);
    return ok;
}

/* v17z : une règle type convert S.from S.to existe-t-elle ? */
int
TclTypeHasVariantRule(Tcl_Interp *interp, TclType *sum, int from, int to)
{
    TypeData *d = TclTypeGetData(interp);
    char key[512];

    if (sum->fields[from].name == NULL || sum->fields[to].name == NULL) {
	return 0;
    }
    snprintf(key, sizeof(key), "%s/%s\1%s/%s", sum->name,
	    Tcl_GetString(sum->fields[from].name), sum->name,
	    Tcl_GetString(sum->fields[to].name));
    return Tcl_FindHashEntry(&d->converts, key) != NULL;
}

int
TclTypeVariantConvert(Tcl_Interp *interp, TclType *sum, int from,
	Tcl_Obj *content, int to, Tcl_Obj **resPtr)
{
    TypeData *d = TclTypeGetData(interp);
    TclTypeField *ff, *tf;
    Tcl_HashEntry *hPtr;
    Tcl_Obj *res = NULL;
    const char *fn, *tn;
    char key[512];

    if (sum == NULL || sum->kind != TCLT_SUM || from < 0 || to < 0
	    || from >= (int) sum->nfields || to >= (int) sum->nfields) {
	ERR(interp, "VARIANT", "no such variant");
	return TCL_ERROR;
    }
    ff = &sum->fields[from];
    tf = &sum->fields[to];
    fn = TclTypeMemberName(sum, from);		/* v18b : un littéral aussi */
    tn = TclTypeMemberName(sum, to);
    if (from == to) {
	*resPtr = Tcl_DuplicateObj(content);
	return TCL_OK;
    }
    snprintf(key, sizeof(key), "%s/%s\1%s/%s", sum->name, fn, sum->name, tn);
    hPtr = Tcl_FindHashEntry(&d->converts, key);
    if (hPtr != NULL) {
	res = ApplyConvert(interp, (Tcl_Obj *) Tcl_GetHashValue(hPtr),
		content);
	if (res == NULL) {
	    return TCL_ERROR;
	}
    } else if (TclTypeVariantIncludes(ff, tf) && TclTypeVariantIncludes(tf, ff)) {
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "the current variant of %s is \"%s\", not \"%s\"; both "
		    "have the same form, so reading one as the other needs a "
		    "rule: type convert %s/%s %s/%s {{x} ...}", sum->name, fn,
		    tn, sum->name, fn, sum->name, tn));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "VARIANT", (char *) NULL);
	}
	return TCL_ERROR;
    } else if (ff->type != NULL && tf->type != NULL) {
	Tcl_Obj *cur = TclNewAnnotated(interp, ff->type, -1, content), *out;

	Tcl_IncrRefCount(cur);
	if (TclTypeCast(interp, cur, tf->type, &out) != TCL_OK) {
	    Tcl_DecrRefCount(cur);
	    if (interp != NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"the current variant of %s is \"%s\", not \"%s\", and "
			"its value \"%s\" can't be read as %s", sum->name, fn,
			tn, Tcl_GetString(content), tf->type->name));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "VARIANT",
			(char *) NULL);
	    }
	    return TCL_ERROR;
	}
	Tcl_IncrRefCount(out);
	res = Tcl_DuplicateObj(TCL_ANNOT_CONTENT(out));
	Tcl_DecrRefCount(out);
	Tcl_DecrRefCount(cur);
    } else {
	ERR(interp, "VARIANT", "the current variant of %s is \"%s\", not "
		"\"%s\", and its value \"%s\" can't be read as that variant",
		sum->name, fn, tn, Tcl_GetString(content));
	return TCL_ERROR;
    }
    if ((TclSumTagged(sum) ? (tf->type != NULL && TclTypeValidate(interp,
	    tf->type, res, -1, NULL) != TCL_OK)
	    : TclTypeValidate(interp, sum, res, to, NULL) != TCL_OK)) {
	/* v16w : une somme balisée : res est la charge de la variante */
	TclDiscard(res);
	return TCL_ERROR;
    }
    *resPtr = res;
    return TCL_OK;
}
