/*
 * tclTypeCollections.c --
 *
 *	Les collections typées : le type d'objet "typeref" (le T résolu),
 *	la vue liste des valeurs annotées et leurs éléments typés, la
 *	fabrication et la normalisation des valeurs typées, les étiquettes
 *	{nom:}. TIP « Types ».
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#include "tclTypes.h"
#include "tclAnnotInt.h"

/* --------------------------------------------------------------------
 * Type d'objet "typeref" : le T résolu
 * -------------------------------------------------------------------- */

static Tcl_FreeInternalRepProc	FreeTypeRef;
static Tcl_DupInternalRepProc	DupTypeRef;
static Tcl_UpdateStringProc	UpdateStringOfTypeRef;
static Tcl_SetFromAnyProc	SetTypeRefFromAny;

const Tcl_ObjType tclTypeRefObjType = {
    "typeref", FreeTypeRef, DupTypeRef, UpdateStringOfTypeRef,
    SetTypeRefFromAny, TCL_OBJTYPE_V0
};

/* v16u : une référence de type garde la table de son type en vie. */
static void
FreeTypeRef(Tcl_Obj *objPtr)
{
    TclTypeRelease(TYPEREF_TP(objPtr));
}

static void
DupTypeRef(Tcl_Obj *srcPtr, Tcl_Obj *dupPtr)
{
    Tcl_ObjInternalRep ir;

    TclTypeHold(TYPEREF_TP(srcPtr));
    ir.twoPtrValue = srcPtr->internalRep.twoPtrValue;	/* (type, variante + 1) */
    Tcl_StoreInternalRep(dupPtr, &tclTypeRefObjType, &ir);
}

static void
UpdateStringOfTypeRef(Tcl_Obj *objPtr)
{
    const TclType *tp = TYPEREF_TP(objPtr);

    Tcl_InitStringRep(objPtr, tp->name, (Tcl_Size) strlen(tp->name));
}

static int
SetTypeRefFromAny(Tcl_Interp *interp, Tcl_Obj *objPtr)
{
    (void)objPtr;
    if (interp != NULL) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj(
		"type references cannot be created from strings",
		TCL_AUTO_LENGTH));
    }
    return TCL_ERROR;
}

Tcl_Obj *
TclAnnotTypeRefObj(Tcl_Interp *interp, TclType *tp, int variant)
{
    RefData *rd;
    char key[64];
    int isNew, slot = variant + 1;
    Tcl_HashEntry *hPtr;
    Tcl_Obj *tPtr;
    Tcl_ObjInternalRep ir;

    if (tp->variantOf != NULL && variant < 0) {
	/* v18b : une valeur de S/v a toujours la variante v (son type est
	 * S/v : un contrat de variable, un argument, un élément) */
	variant = (int) tp->variantIdx;
	slot = variant + 1;
    }
    if (slot >= 0 && slot < 8 && tp->refCache[slot] != NULL) {
	return tp->refCache[slot];	/* le cas courant : sans hachage */
    }
    rd = TclAnnotRefData(interp);
    snprintf(key, sizeof(key), "%p/%d", (void *) tp, variant);
    hPtr = Tcl_CreateHashEntry(&rd->refs, key, &isNew);
    if (!isNew) {
	tPtr = (Tcl_Obj *) Tcl_GetHashValue(hPtr);
	if (slot >= 0 && slot < 8) {
	    tp->refCache[slot] = tPtr;
	}
	return tPtr;
    }
    tPtr = Tcl_NewObj();
    TclTypeHold(tp);
    TYPEREF_IR_SET(&ir, tp, variant);
    Tcl_StoreInternalRep(tPtr, &tclTypeRefObjType, &ir);
    TclInvalidateStringRep(tPtr);	/* Tcl_NewObj() donne "" : à invalider */
    Tcl_IncrRefCount(tPtr);
    Tcl_SetHashValue(hPtr, tPtr);
    if (slot >= 0 && slot < 8) {
	tp->refCache[slot] = tPtr;
    }
    return tPtr;
}

#ifdef TCL_OBJTYPE_V2
/*
 * Renvoie le contenu V et 1 si sa vue est une liste, 0 s'il est un élément
 * unique. En cas de contenu brut invalide, le contenu est vu comme scalaire.
 */
static int
AnnotListView(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Obj **contentPtr)
{
    int status, variant = -1;
    TclType *tp = NULL;
    Tcl_Obj *content;
    TclTypeKind kind;

    (void) interp;
    if (TclAnnotResolve(NULL, aPtr, NULL, &status, &tp, &variant,
	    &content) != TCL_OK) {
	*contentPtr = TCL_ANNOT_V(aPtr);
	return 0;
    }
    *contentPtr = content;
    if (status == TCLA_PLAIN || status == TCLA_EMPTY) {
	return 1;			/* sans type : liste ordinaire de Tcl */
    }
    if (status == TCLA_RAW) {
	variant = -1;
	if (TclTypeValidate(NULL, tp, content, -1, &variant) != TCL_OK) {
	    return 0;
	}
    }
    if (tp != NULL && TclTypedCommandKind(aPtr) == 's') {
	/* 13 décembre : un appel /s se lit en mots source */
	Tcl_Obj *w = TclAnnotWordsView(aPtr, content);

	if (w != NULL) {
	    *contentPtr = w;
	    return 1;
	}
	return 0;
    }
    kind = TclAnnotEffectiveKind(tp, variant, content);
    /* v16t : les conteneurs (list, dict, produit) se déplient ; un scalaire
     * (chaîne, nombre, littéral d'une somme) est UN élément : une chaîne
     * n'est jamais relue comme une liste. Un produit se déplie en ses
     * champs, chacun dans son type. */
    return kind == TCLT_LIST || kind == TCLT_DICT || kind == TCLT_PRODUCT;
}

/*
 * Éléments typés d'une liste annotée. Les éléments d'une liste de type
 * list.T sont stockés dans V sans annotation ; à la lecture par la vue
 * liste (lindex, foreach, lmap, lrange...) ils sont enveloppés, une fois
 * pour toutes, dans le type T des éléments (dans V même, à la place de
 * l'élément nu : la chaîne ne change pas). Un élément déjà annoté (balise
 * explicite {i}5 d'une somme) est laissé tel quel.
 */

static TclType *
AnnotListElemTypeAt(Tcl_Obj *aPtr, Tcl_Size index);
static Tcl_Obj *TypeNotesOnly(Tcl_Obj *e, TclType *et);

/*
 * v17e : un élément lu dans un conteneur prend le type de ses éléments ;
 * pas sous any ni un méta-type : il reste tel quel (nu, typé, noté).
 */
static Tcl_Obj *NewTypeRefNoCache(TclType *tp, int variant);

Tcl_Obj *
TclAnnotWrapElem(Tcl_Obj *e, TclType *et, int variant)
{
    if (et == NULL || TclTypeIsAny(et)) {
	return e;
    }
    return TclAnnotMake(e, NewTypeRefNoCache(et, variant));
}

static TclType *
AnnotListElemType(Tcl_Obj *aPtr)
{
    return AnnotListElemTypeAt(aPtr, -1);
}

/*
 * v16t : le type de l'élément INDEX de la vue liste de A : list.T -> T ;
 * produit -> le type du champ INDEX (index < 0 : NULL, les champs n'ont pas
 * un type commun). NULL : élément laissé tel quel.
 */
static TclType *
AnnotListElemTypeAt(Tcl_Obj *aPtr, Tcl_Size index)
{
    int status, variant = -1;
    TclType *tp = NULL, *lt;
    Tcl_Obj *content;

    if (TclAnnotResolve(NULL, aPtr, NULL, &status, &tp, &variant,
	    &content) != TCL_OK) {
	return NULL;
    }
    if (status == TCLA_PLAIN || status == TCLA_EMPTY) {
	return NULL;
    }
    if (status == TCLA_RAW) {
	variant = -1;
	if (TclTypeValidate(NULL, tp, content, -1, &variant) != TCL_OK) {
	    return NULL;
	}
    }
    lt = tp;
    if (TclSumTagged(tp)) {
	/* v16w : "v charge" : la variante (texte), puis la charge */
	Tcl_Obj *pl;
	int vv = TclSumDecode(tp, content, &pl);

	if (index == 1 && vv >= 0 && tp->fields[vv].type != NULL) {
	    return tp->fields[vv].type;
	}
	return NULL;
    }
    if (tp->kind == TCLT_SUM) {
	if (variant < 0 || variant >= (int) tp->nfields
		|| tp->fields[variant].type == NULL) {
	    return NULL;
	}
	lt = tp->fields[variant].type;
    }
    {
	int d;

	for (d = 0; lt->kind == TCLT_SUM && d < 16; d++) {
	    int v2 = -1;

	    if (TclTypeValidate(NULL, lt, content, -1, &v2) != TCL_OK
		    || v2 < 0 || lt->fields[v2].type == NULL) {
		return NULL;
	    }
	    lt = lt->fields[v2].type;
	}
    }
    if (lt->kind == TCLT_PRODUCT) {
	if (index < 0 || index >= lt->nfields) {
	    return NULL;
	}
	return lt->fields[index].type;
    }
    if (lt->kind != TCLT_LIST || lt->elem == NULL
	    || (TclTypeIsPlainString(lt->elem) && strcmp(lt->name, "list") == 0)) {
	/* La liste nue {list} : ses éléments restent du texte Tcl ordinaire,
	 * qui peut être lui-même une liste ({a b {c d}}, lindex $L 2 1) ; pas
	 * d'enveloppe. Le type d'un tel élément se lit par $L(i). Avec
	 * list.string (ou tout autre type d'éléments), l'élément est atomique :
	 * une valeur annotée est UN SEUL élément pour les commandes de liste. */
	return NULL;
    }
    return lt->elem;
}

/* Comme TclAnnotTypeRefObj, sans l'interpréteur (les procédures de liste n'en ont
 * pas toujours) et sans la table : objet neuf, refcount 0. */
static Tcl_Obj *
NewTypeRefNoCache(TclType *tp, int variant)
{
    Tcl_Obj *tPtr;
    Tcl_ObjInternalRep ir;

    if (variant + 1 >= 0 && variant + 1 < 8 && tp->refCache[variant + 1]) {
	return tp->refCache[variant + 1];	/* partagé, déjà interné */
    }
    tPtr = Tcl_NewObj();

    TclTypeHold(tp);
    TYPEREF_IR_SET(&ir, tp, variant);
    Tcl_StoreInternalRep(tPtr, &tclTypeRefObjType, &ir);
    TclInvalidateStringRep(tPtr);
    return tPtr;
}

/* v16s : un type d'élément scalaire simple (int, double, string, non
 * nominal, sans représentation binaire) : ses éléments restent nus. */
inline int
TclAnnotPlainScalarElem(const TclType *et)
{
    /* v16t : pas string : une chaîne nue serait relue comme une liste
     * (foreach x $L {foreach m $x ...}) ; elle reste typée, donc atomique */
    return et != NULL && !et->nominal && et->binLink == NULL
	    && et->binKind == TCLBIN_NONE && et->bitWidth == 0
	    && !TclTypeIsAny(et) && (et->kind == TCLT_DOUBLE
	    || et->kind == TCLT_INT);
}

/*
 * v17b : une union entier | double (le nombre de Tcl). Ses formes
 * canoniques sont disjointes : la valeur nue redit son alternative, rien
 * n'est perdu à la laisser nue dans une boucle (comme list.int, list.double).
 */
static int
NumUnionElem(const TclType *et)
{
    const TclType *a, *b;

    if (et == NULL || et->kind != TCLT_SUM || et->sumMode != TCLT_SUM_UNION
	    || et->nfields != 2 || et->binTag != NULL) {
	return 0;
    }
    a = et->fields[0].type;
    b = et->fields[1].type;
    return a != NULL && b != NULL && TclAnnotPlainScalarElem(a) && TclAnnotPlainScalarElem(b)
	    && a->kind != b->kind;
}

int
TclTypeIsNumUnion(const TclType *et)
{
    return NumUnionElem(et)
	    && (et->fields[0].type->kind == TCLT_INT
		|| et->fields[0].type->kind == TCLT_DOUBLE)
	    && (et->fields[1].type->kind == TCLT_INT
		|| et->fields[1].type->kind == TCLT_DOUBLE);
}

/* les éléments qu'une boucle peut rendre nus */
int
TclAnnotBareLoopElem(const TclType *et)
{
    return TclAnnotPlainScalarElem(et) || NumUnionElem(et);
}

/*
 * v16t : les champs d'un produit, chacun dans son type (nombres simples
 * laissés nus, comme les éléments d'une list.double).
 */
static void
AnnotWrapFields(Tcl_Obj *aPtr, Tcl_Obj *v, Tcl_Size from, Tcl_Size to)
{
    Tcl_Size n, i;
    Tcl_Obj *e, *w;
    TclType *ft;
    int variant;

    if (Tcl_IsShared(v) || TclIsCompact(v)
	    || Tcl_ListObjLength(NULL, v, &n) != TCL_OK) {
	return;
    }
    if (from < 0) {
	from = 0;
    }
    if (to >= n) {
	to = n - 1;
    }
    for (i = from; i <= to; i++) {
	ft = AnnotListElemTypeAt(aPtr, i);
	if (ft == NULL || TclAnnotBareLoopElem(ft)
		|| Tcl_ListObjIndex(NULL, v, i, &e) != TCL_OK || e == NULL
		|| TCL_ANNOT_P(e)) {
	    continue;
	}
	variant = -1;
	if (ft->kind == TCLT_SUM
		&& TclTypeValidate(NULL, ft, e, -1, &variant) != TCL_OK) {
	    continue;
	}
	w = TclAnnotWrapElem(e, ft, variant);
	Tcl_ListObjReplace(NULL, v, i, 1, 1, &w);
    }
}

static void
AnnotWrapElems(Tcl_Obj *aPtr, Tcl_Obj *v, Tcl_Size from, Tcl_Size to)
{
    TclType *et = AnnotListElemType(aPtr);
    Tcl_Size n, i;
    Tcl_Obj *e, *w;
    int variant;

    if (et == NULL) {
	AnnotWrapFields(aPtr, v, from, to);
	return;
    }
    if (Tcl_IsShared(v) || TclIsCompact(v)
	    || Tcl_ListObjLength(NULL, v, &n) != TCL_OK) {
	return;
    }
    if (TclAnnotBareLoopElem(et)) {
	/* v16s : les éléments d'une liste de scalaires simples restent nus
	 * dans le contenu ; lassign, lrange, foreach les rendent nus,
	 * lindex et $L(i) en font une valeur typée à la demande */
	return;
    }
    if (from < 0) {
	from = 0;
    }
    if (to >= n) {
	to = n - 1;
    }
    if (to > from) {
	/* v16s : plusieurs éléments : un seul remplacement de la liste (au
	 * lieu d'un Tcl_ListObjReplace par élément) */
	Tcl_Obj **ev, **nv;
	Tcl_Size k;

	if (Tcl_ListObjGetElements(NULL, v, &n, &ev) != TCL_OK) {
	    return;
	}
	nv = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (to - from + 1));
	for (i = from, k = 0; i <= to; i++, k++) {
	    e = ev[i];
	    nv[k] = e;
	    if (e != NULL && TCL_ANNOT_P(e)) {
		/* v18k : un élément noté prend aussi le type de la liste */
		nv[k] = TypeNotesOnly(e, et);
		continue;
	    }
	    if (e == NULL) {
		continue;
	    }
	    variant = -1;
	    if (et->kind == TCLT_SUM
		    && TclTypeValidate(NULL, et, e, -1, &variant) != TCL_OK) {
		continue;
	    }
	    nv[k] = TclAnnotWrapElem(e, et, variant);
	}
	Tcl_ListObjReplace(NULL, v, from, to - from + 1, to - from + 1, nv);
	Tcl_Free(nv);
	return;
    }
    for (i = from; i <= to; i++) {
	if (Tcl_ListObjIndex(NULL, v, i, &e) != TCL_OK || e == NULL) {
	    continue;
	}
	if (TCL_ANNOT_P(e)) {
	    /* v18k : un élément noté prend aussi le type de la liste */
	    w = TypeNotesOnly(e, et);
	    if (w != e) {
		Tcl_ListObjReplace(NULL, v, i, 1, 1, &w);
	    }
	    continue;
	}
	variant = -1;
	if (et->kind == TCLT_SUM
		&& TclTypeValidate(NULL, et, e, -1, &variant) != TCL_OK) {
	    continue;
	}
	w = TclAnnotWrapElem(e, et, variant);	/* partagé */
	Tcl_ListObjReplace(NULL, v, i, 1, 1, &w);
    }
}

/*
 * Cas courant des procédures de liste : A typé (référence de type, sans
 * note) par un type liste dont les éléments sont typés. Rend le type liste
 * et V, ou NULL (cas général : AnnotListView, AnnotListElemType).
 */
inline TclType *
TclAnnotFastListType(Tcl_Obj *aPtr, Tcl_Obj **vPtr)
{
    Tcl_Obj *t = TclTypedRef(aPtr);
    TclType *lt;

    if (t == NULL) {
	return NULL;
    }
    lt = TYPEREF_TP(t);
    if (lt->kind != TCLT_LIST || lt->elem == NULL) {
	return NULL;
    }
    *vPtr = TclTypedContent(aPtr);
    return lt;
}

/*
 * Même chose pour un produit (lassign $p x y, lindex $p 0) : A typé par un
 * produit (référence de type sans note, donc validé), contenu V ordinaire
 * (ni en cases, ni vue sur une case). Rend le produit et V, ou NULL.
 */
static inline TclType *
FastProductType(Tcl_Obj *aPtr, Tcl_Obj **vPtr)
{
    Tcl_Obj *t = TclTypedRef(aPtr), *v;
    TclType *pt;

    if (t == NULL) {
	return NULL;
    }
    v = TclTypedContent(aPtr);
    pt = TYPEREF_TP(t);
    if (pt->kind != TCLT_PRODUCT || TclIsCompact(v) || TclIsCompactElem(v)) {
	return NULL;
    }
    *vPtr = v;
    return pt;
}

/*
 * foreach, lmap : la liste à parcourir pour une liste typée A. Si TOUS les
 * éléments de V sont des valeurs typées (les éléments sont typés dans V,
 * une fois pour toutes, s'il n'est pas partagé), la boucle parcourt V comme
 * une liste ordinaire : chaque variable reçoit l'élément typé, sans passer
 * par les procédures de liste abstraite à chaque tour. Sinon NULL : la
 * boucle passe par A (TclAnnotListIndex), comme avant.
 */
Tcl_Obj *
TclAnnotIterList(Tcl_Obj *aPtr)
{
    Tcl_Obj *v, **ev;
    Tcl_Size n, i;
    int pass;

    if (!TclIsAnnotated(aPtr)
	    || TclAnnotFastListType(aPtr, &v) == NULL
	    || AnnotListElemType(aPtr) == NULL) {
	return NULL;
    }
    if (TclIsCompact(v)) {
	/* 23/11 : des scalaires nus : la boucle lit les cases elles-mêmes
	 * (liste abstraite), sans liste d'objets à côté */
	if (TclCompactScalarList(v)) {
	    /* nus : les cases ; typés : A, élément par élément */
	    return TclAnnotBareLoopElem(AnnotListElemType(aPtr)) ? v : NULL;
	}
	/* en cases : la liste des éléments gardée à côté des cases (des vues),
	 * privée à V, typée sur place comme une liste ordinaire */
	v = TclCompactCache(v);
	if (v == NULL) {
	    return NULL;
	}
    }
    {
	/*
	 * v16s : une liste de scalaires simples (list.int, list.double,
	 * list.string) : la boucle parcourt le contenu, ses éléments nus. Ils
	 * ont été vérifiés à l'entrée (le type de la liste) ; les envelopper un
	 * à un (un objet par élément, refait pour chaque liste neuve) coûtait
	 * 2,5 fois la boucle. Une variable typée ou une procédure typée qui
	 * les reçoit les revérifie. Les listes de produits, de sommes, de any,
	 * de types nominaux gardent leurs éléments typés.
	 */
	if (TclAnnotBareLoopElem(AnnotListElemType(aPtr))) {
	    return v;
	}
    }
    for (pass = 0; pass < 2; pass++) {
	if (Tcl_ListObjGetElements(NULL, v, &n, &ev) != TCL_OK) {
	    return NULL;
	}
	for (i = 0; i < n && TCL_ANNOT_P(ev[i]); i++) {
	}
	if (i == n) {
	    return v;
	}
	if (pass == 1 || Tcl_IsShared(v)) {
	    return NULL;
	}
	AnnotWrapElems(aPtr, v, i, TCL_SIZE_MAX);
    }
    return NULL;
}

Tcl_Size
TclAnnotListLength(Tcl_Obj *aPtr)
{
    Tcl_Obj *v;
    Tcl_Size n;

    if (TclAnnotFastListType(aPtr, &v) != NULL || FastProductType(aPtr, &v) != NULL) {
	return (Tcl_ListObjLength(NULL, v, &n) == TCL_OK) ? n : 1;
    }

    if (!AnnotListView(NULL, aPtr, &v)) {
	return 1;
    }
    return (Tcl_ListObjLength(NULL, v, &n) == TCL_OK) ? n : 1;
}

/* v17a : un élément noté sans type (ses notes gardées par le constructeur)
 * se lit comme un élément du type de la liste, avec ses notes. */
static Tcl_Obj *
TypeNotesOnly(Tcl_Obj *e, TclType *et)
{
    Tcl_Obj *t0, *n0;
    TclAnnotView ev_[1];

    if (et == NULL || TclTypeIsAny(et)) {
	return e;			/* v17e : any, méta-type */
    }
    if (e == NULL || et == NULL || !TclIsAnnotated(e)
	    || TclTypeIsPlainString(et)) {
	return e;			/* {list}, list.string : texte ordinaire */
    }
    TclAnnotViewTN(TclAnnotGetView(e, ev_), &t0, &n0);
    if (t0 != NULL || n0 == NULL) {
	return e;
    }
    return TclAnnotWrapElem(e, et, -1);
}

static int AnnotListIndexGeneral(Tcl_Interp *interp, Tcl_Obj *aPtr,
	Tcl_Size index, Tcl_Obj **elemPtr);

int
TclAnnotListIndex(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Size index,
	Tcl_Obj **elemPtr)
{
    Tcl_Obj *v;
    TclType *lt = TclAnnotFastListType(aPtr, &v);

    if (lt != NULL) {
	/* 23/11 : la spécialisation du type, s'il en a une */
	const TclTypeOps *ops = TclTypeOpsOf(lt);

	if (ops != NULL && ops->index != NULL) {
	    Tcl_Obj *r = ops->index(lt, v, index);

	    if (r != NULL && TclTypeOpsMode() == TCL_TYPE_OPS_CHECK) {
		/* le chemin général aussi, et la comparaison */
		Tcl_Obj *g = NULL;
		int rc;

		Tcl_IncrRefCount(r);
		rc = AnnotListIndexGeneral(interp, aPtr, index, &g);
		if (rc == TCL_OK) {
		    if (g != NULL) {
			Tcl_IncrRefCount(g);
		    }
		    TclTypeOpsSame(ops->name, r, g);
		    if (g != NULL) {
			g->refCount--;	/* rendu tel qu'il est venu (compte 0 s'il
					 * est neuf), sans le libérer */
		    }
		}
		Tcl_DecrRefCount(r);
		*elemPtr = g;
		return rc;
	    }
	    if (r != NULL) {
		*elemPtr = r;
		return TCL_OK;
	    }
	}
    }
    return AnnotListIndexGeneral(interp, aPtr, index, elemPtr);
}

static int
AnnotListIndexGeneral(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Size index,
	Tcl_Obj **elemPtr)
{
    Tcl_Obj *v;
    TclType *lt = TclAnnotFastListType(aPtr, &v);

    if (lt != NULL && TclIsCompact(v)) {
	/* liste typée en cases : la vue sur la case, typée (refcount 0),
	 * sans repasser par la résolution du type */
	Tcl_Obj *c = TclCompactElement(v, index);

	*elemPtr = (c != NULL) ? TclAnnotWrapElem(c, lt->elem, -1) : NULL;
	return TCL_OK;
    }
    if (lt != NULL && TclIsCompactElem(v)) {
	/* une ligne d'une liste en cases (list(n).T) : la partie lue dans la
	 * case est neuve (refcount 0), typée ici */
	Tcl_Obj *c = NULL;

	Tcl_ListObjIndex(NULL, v, index, &c);
	*elemPtr = (c != NULL) ? TclAnnotWrapElem(c, lt->elem, -1) : NULL;
	return TCL_OK;
    }
    if (lt != NULL && Tcl_ListObjIndex(NULL, v, index, elemPtr) == TCL_OK
	    && *elemPtr != NULL && TCL_ANNOT_P(*elemPtr)) {
	*elemPtr = TypeNotesOnly(*elemPtr, lt->elem);
	return TCL_OK;			/* élément déjà typé dans V */
    }
    if (lt != NULL && *elemPtr != NULL && TclAnnotPlainScalarElem(lt->elem)) {
	/* 23/11 : un scalaire simple, laissé nu dans V (v16s) : l'enveloppe
	 * neuve tout de suite, sans repasser par la vue, la résolution du
	 * type de la liste et la vérification de l'élément */
	*elemPtr = TclAnnotWrapElem(*elemPtr, lt->elem, -1);
	return TCL_OK;
    }
    if (lt == NULL && (lt = FastProductType(aPtr, &v)) != NULL
	    && index >= 0 && index < lt->nfields) {
	/* le champ INDEX d'un produit : déjà typé dans V, ou un nombre
	 * simple laissé nu dans V, typé ici (objet neuf, comme ci-dessous) */
	TclType *ft = lt->fields[index].type;
	Tcl_Obj *e = NULL;

	if (Tcl_ListObjIndex(NULL, v, index, &e) == TCL_OK && e != NULL) {
	    if (TCL_ANNOT_P(e)) {
		*elemPtr = TypeNotesOnly(e, ft);
		return TCL_OK;
	    }
	    if (TclAnnotPlainScalarElem(ft)) {
		/* typé une fois pour toutes dans un V privé, comme le fait la
		 * lecture $p(x) : le lassign suivant n'alloue plus rien */
		*elemPtr = TclAnnotWrapElem(e, ft, -1);
		if (!Tcl_IsShared(v) && TclHasInternalRep(v, &tclListType)) {
		    Tcl_ListObjReplace(NULL, v, index, 1, 1, elemPtr);
		}
		return TCL_OK;
	    }
	}
    }
    if (AnnotListView(interp, aPtr, &v)) {
	if (TclIsCompact(v)) {
	    /* une case : un élément neuf, typé (refcount 0, comme lseq) */
	    TclType *et = AnnotListElemTypeAt(aPtr, index);
	    Tcl_Obj *c = TclCompactElement(v, index);

	    *elemPtr = (c != NULL && et != NULL)
		    ? TclAnnotWrapElem(c, et, -1) : c;
	    return TCL_OK;
	}
	AnnotWrapElems(aPtr, v, index, index);
	if (Tcl_ListObjIndex(interp, v, index, elemPtr) != TCL_OK) {
	    return TCL_ERROR;
	}
	*elemPtr = TypeNotesOnly(*elemPtr, AnnotListElemTypeAt(aPtr, index));
	if (*elemPtr != NULL && !TCL_ANNOT_P(*elemPtr)) {
	    /*
	     * V partagé (une partie lue par chemin, une valeur copiée) :
	     * l'élément n'a pas pu être typé dans V. Il est typé ici, objet
	     * neuf (refcount 0, comme pour lseq) : l'élément d'une list.T est
	     * toujours un T, que V soit partagé ou non.
	     */
	    TclType *et = AnnotListElemTypeAt(aPtr, index);
	    int variant = -1;

	    if (et != NULL && !(et->kind == TCLT_SUM && TclTypeValidate(NULL,
		    et, *elemPtr, -1, &variant) != TCL_OK)) {
		*elemPtr = TclAnnotWrapElem(*elemPtr, et, variant);
	    }
	}
	return TCL_OK;
    }
    *elemPtr = (index == 0) ? aPtr : NULL;	/* le scalaire est son élément */
    return TCL_OK;
}

/*
 * v16v : lindex et lassign compilés (listIndexImm) sur une valeur typée par
 * un produit ou une liste typée, contenu ordinaire : l'élément est lu dans V
 * sans passer par les procédures de liste abstraite (longueur puis index).
 * Rend 1 et l'élément (emprunté à V, ou objet neuf vide hors bornes) ; 0 :
 * cas général. Les éléments déjà typés dans V, ceux d'une {list} nue, et
 * les nombres simples d'un produit quand V est privé (typés sur place) ;
 * les autres passent par TclAnnotListIndex.
 */
int
TclAnnotFastIndex(
    Tcl_Obj *aPtr,
    int encodedIndex,		/* index codé (TclIndexEncode) */
    Tcl_Obj **elemPtr)
{
    Tcl_Obj *t, *v, **ev;
    TclType *tp, *et;
    Tcl_Size n, index;

    t = TclTypedRef(aPtr);
    if (t == NULL) {
	return 0;
    }
    v = TclTypedContent(aPtr);
    if (v->typePtr != &tclListType) {
	return 0;
    }
    tp = TYPEREF_TP(t);
    if (tp->kind != TCLT_PRODUCT && (tp->kind != TCLT_LIST
	    || tp->elem == NULL)) {
	return 0;
    }
    if (TclListObjGetElements(NULL, v, &n, &ev) != TCL_OK) {
	return 0;
    }
    index = TclIndexDecode(encodedIndex, n - 1);
    if (index < 0 || index >= n) {
	TclNewObj(*elemPtr);
	return 1;
    }
    if (TclIsAnnotated(ev[index])) {
	Tcl_Obj *t0, *n0;
	TclAnnotView ev_[1];

	TclAnnotViewTN(TclAnnotGetView(ev[index], ev_), &t0, &n0);
	if (t0 == NULL && n0 != NULL) {
	    return 0;			/* v17a : élément noté, sans type : à
					 * envelopper (il gardera ses notes) */
	}
	*elemPtr = ev[index];
	return 1;
    }
    if (tp->kind == TCLT_PRODUCT) {
	if (n != tp->nfields) {
	    return 0;
	}
	et = tp->fields[index].type;
    } else {
	et = tp->elem;
	if (TclTypeIsPlainString(et) && strcmp(tp->name, "list") == 0) {
	    *elemPtr = ev[index];		/* {list} nue : texte ordinaire */
	    return 1;
	}
    }
    if (tp->kind != TCLT_PRODUCT || !TclAnnotPlainScalarElem(et)
	    || Tcl_IsShared(v)) {
	return 0;			/* à envelopper : TclAnnotListIndex */
    }
    /* un nombre simple d'un produit : typé une fois pour toutes dans le V
     * privé (comme TclAnnotListIndex), emprunté ensuite */
    {
	Tcl_Obj *w = TclAnnotWrapElem(ev[index], et, -1);

	Tcl_ListObjReplace(NULL, v, index, 1, 1, &w);
	TclListObjGetElements(NULL, v, &n, &ev);
	*elemPtr = ev[index];
    }
    return 1;
}

int
TclAnnotListGetElements(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Size *objcPtr,
	Tcl_Obj ***objvPtr)
{
    Tcl_Obj *v;

    if (AnnotListView(interp, aPtr, &v)) {
	if (TclIsCompact(v)) {
	    Tcl_Obj *c = TclCompactCache(v);	/* privé à V : enveloppable */

	    AnnotWrapElems(aPtr, c, 0, TCL_SIZE_MAX);
	    return Tcl_ListObjGetElements(interp, c, objcPtr, objvPtr);
	}
	AnnotWrapElems(aPtr, v, 0, TCL_SIZE_MAX);
	return Tcl_ListObjGetElements(interp, v, objcPtr, objvPtr);
    }
    /* Un seul élément : A lui-même (annotation comprise). */
    *objcPtr = 1;
    *objvPtr = TclAnnotSelfCell(aPtr);
    return TCL_OK;
}

/*
 * v18k : ce qui sort d'une collection typée garde son type. CollElemType :
 * le type des éléments de COLL (list.T, dict.T, T pas any), et dans *ctPtr
 * le type de la collection ; NULL sinon.
 */
static TclType *
CollElemType(Tcl_Obj *coll, TclType **ctPtr)
{
    Tcl_Obj *t0, *n0;
    TclType *ct;
    TclAnnotView cv_[1];

    if (coll == NULL || !TclIsAnnotated(coll)) {
	return NULL;
    }
    TclAnnotViewTN(TclAnnotGetView(coll, cv_), &t0, &n0);
    if (!TclAnnotIsTypeRef(t0)) {
	return NULL;
    }
    ct = TYPEREF_TP(t0);
    if ((ct->kind != TCLT_LIST && ct->kind != TCLT_DICT) || ct->elem == NULL
	    || TclTypeIsAny(ct->elem)) {
	return NULL;
    }
    if (ctPtr != NULL) {
	*ctPtr = ct;
    }
    return ct->elem;
}

/*
 * v18k : l'élément E sorti de COLL, dans le type des éléments (un élément
 * noté aussi). loop : pour une boucle (dict for), un scalaire simple reste
 * nu (v16s, comme foreach). Rend E, ou un objet neuf (compte 0).
 */
Tcl_Obj *
TclAnnotElemLike(Tcl_Obj *coll, Tcl_Obj *e, int loop)
{
    TclType *et = CollElemType(coll, NULL);
    int variant = -1;

    if (et == NULL || e == NULL || TclTypeIsPlainString(et)
	    || (loop && TclAnnotBareLoopElem(et))) {
	return e;
    }
    if (TCL_ANNOT_P(e)) {
	return TypeNotesOnly(e, et);
    }
    if (et->kind == TCLT_SUM
	    && TclTypeValidate(NULL, et, e, -1, &variant) != TCL_OK) {
	return e;
    }
    return TclAnnotWrapElem(e, et, variant);
}

/*
 * v18k : LIST (neuve, compte 0), tirée de COLL (une tranche, un tri, un
 * filtre), garde le type de COLL ; asList : une liste des éléments (dict
 * values : list.T d'un dict.T). Rend LIST, ou la valeur typée (compte 0).
 */
Tcl_Obj *
TclAnnotCollLike(Tcl_Interp *interp, Tcl_Obj *coll, Tcl_Obj *list, int asList)
{
    TclType *ct = NULL, *et = CollElemType(coll, &ct), *rt;

    if (et == NULL || list == NULL || Tcl_IsShared(list)) {
	return list;
    }
    rt = TclTypeListOf(interp, et);
    if (rt == NULL) {
	Tcl_ResetResult(interp);
	return list;
    }
    if (!asList && ct != rt) {
	/* une collection nominale (poly), à longueur ou à prédicat : la
	 * tranche, le tri, le filtre gardent son type s'ils y entrent
	 * (validés), sinon list.T ; dict.T reste dict.T */
	Tcl_Obj *r;
	Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	int variant = -1;

	Tcl_IncrRefCount(list);
	r = (TclTypeValidate(NULL, ct, list, -1, &variant) == TCL_OK)
		? TclNewAnnotated(interp, ct, variant, list) : NULL;
	Tcl_RestoreInterpState(interp, st);
	if (r != NULL) {
	    Tcl_DecrRefCount(list);
	    return r;
	}
	list->refCount--;
	if (ct->kind == TCLT_DICT) {
	    return list;
	}
    }
    return TclNewAnnotatedOwn(list, TclTypeRefFor(interp, rt, -1));
}

static int
AnnotListSlice0(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Size from,
	Tcl_Size to, Tcl_Obj **newPtr);

int
TclAnnotListSlice(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Size from, Tcl_Size to,
	Tcl_Obj **newPtr)
{
    int rc = AnnotListSlice0(interp, aPtr, from, to, newPtr);

    if (rc == TCL_OK && *newPtr != NULL && (*newPtr)->refCount == 0) {
	*newPtr = TclAnnotCollLike(interp, aPtr, *newPtr, 0);	/* v18k */
    }
    return rc;
}

static int
AnnotListSlice0(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Size from,
	Tcl_Size to, Tcl_Obj **newPtr)
{
    Tcl_Obj **elv, *v;
    Tcl_Size n, i;

    /* une tranche vide (le reste de lassign $p x y) : rien à typer */
    if ((TclAnnotFastListType(aPtr, &v) != NULL || FastProductType(aPtr, &v) != NULL)
	    && Tcl_ListObjLength(NULL, v, &n) == TCL_OK
	    && (from > to || from >= n || to < 0)) {
	*newPtr = Tcl_NewObj();
	return TCL_OK;
    }
    /* v16s : lrange $L end-1 end ne type que la tranche (pas toute la
     * liste) quand le contenu est privé */
    if (TclAnnotFastListType(aPtr, &v) != NULL && !TclIsCompact(v)
	    && !Tcl_IsShared(v)
	    && Tcl_ListObjLength(NULL, v, &n) == TCL_OK) {
	if (from < 0) {
	    from = 0;
	}
	if (to >= n) {
	    to = n - 1;
	}
	if (from > to) {
	    *newPtr = Tcl_NewObj();
	    return TCL_OK;
	}
	AnnotWrapElems(aPtr, v, from, to);
	if (Tcl_ListObjGetElements(NULL, v, &n, &elv) == TCL_OK) {
	    for (i = from; i <= to && TCL_ANNOT_P(elv[i]); i++) {
	    }
	    if (i > to) {
		*newPtr = Tcl_NewListObj(to - from + 1, elv + from);
		return TCL_OK;
	    }
	}
    }
    if (TclAnnotListGetElements(interp, aPtr, &n, &elv) != TCL_OK) {
	return TCL_ERROR;
    }
    if (from < 0) {
	from = 0;
    }
    if (to >= n) {
	to = n - 1;
    }
    *newPtr = (from > to) ? Tcl_NewObj()
	    : Tcl_NewListObj(to - from + 1, elv + from);
    return TCL_OK;
}

int
TclAnnotListReverse(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Obj **newPtr)
{
    Tcl_Obj **elv, *l;
    Tcl_Size n, i;

    if (TclAnnotListGetElements(interp, aPtr, &n, &elv) != TCL_OK) {
	return TCL_ERROR;
    }
    l = Tcl_NewObj();
    for (i = n; i > 0; i--) {
	Tcl_ListObjAppendElement(NULL, l, elv[i - 1]);
    }
    *newPtr = TclAnnotCollLike(interp, aPtr, l, 0);	/* v18k */
    return TCL_OK;
}

/*
 * Met à jour A avec le nouveau contenu W (objet neuf, refcount 0 ou plus) :
 * revalidation contre le type, nouvelle variante pour une somme, V et T
 * remplacés dans la représentation interne, chaîne invalidée. A inchangé
 * en cas d'erreur.
 */
int
TclAnnotSetContent(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Obj *wPtr)
{
    int status, variant = -1;
    TclType *tp = NULL;
    Tcl_Obj *content, *nPtr, *oldV, *oldT, *newV, *newT, *keepNotes = NULL;

    /*
     * 13 décembre : un appel en forme de liste (command/l) reste un appel
     * quand on le complète (linsert, lappend, lreplace, lset) : une commande
     * de liste travaille sur la forme liste, la variante est gardée.
     */
    if (wPtr != NULL && interp != NULL) {
	/* 13 décembre : un verbe complété (lappend f x) ou changé (lset f 0)
	 * reste un verbe : son préfixe est relu (qualification, espèce) */
	TclType *vt = NULL;

	(void) TclAnnotInfo(aPtr, NULL, &vt, NULL, NULL);
	if (vt != NULL && TclTypeIsVerb(vt)) {
	    /* sa signature ne suit pas : une autre arité (lsort -command
	     * complète ainsi le préfixe pour l'appeler) ; verb tout court */
	    const TclType *root = TclTypeParse(interp, "verb", 4);
	    Tcl_Obj *c = Tcl_DuplicateObj(wPtr), *nv, *oc = NULL, *o0, *n0;
	    int sp = -1, same = 0, ov = -1;

	    /* le même verbe (le premier mot, et la lambda) : son espèce est
	     * gardée, sans le rechercher (lsort l'appelle à chaque paire) */
	    if (TclAnnotInfo(aPtr, &oc, NULL, &ov, NULL) == 1 && oc != NULL
		    && ov >= 0 && Tcl_ListObjIndex(NULL, oc, 0, &o0) == TCL_OK
		    && Tcl_ListObjIndex(NULL, c, 0, &n0) == TCL_OK
		    && o0 != NULL && n0 != NULL
		    && strcmp(Tcl_GetString(o0), Tcl_GetString(n0)) == 0) {
		same = 1;
		if (strcmp(Tcl_GetString(n0), "::apply") == 0) {
		    Tcl_Obj *o1 = NULL, *n1 = NULL;

		    Tcl_ListObjIndex(NULL, oc, 1, &o1);
		    Tcl_ListObjIndex(NULL, c, 1, &n1);
		    same = (o1 != NULL && n1 != NULL && strcmp(Tcl_GetString(o1),
			    Tcl_GetString(n1)) == 0);
		}
	    }
	    if (same) {
		sp = ov;
	    } else if (TclVerbNormalize(interp, root, c, &sp) != TCL_OK) {
		TclDiscard(c);
		return TCL_ERROR;
	    }
	    nv = TclNewAnnotated(interp, (TclType *) root, sp, c);
	    Tcl_IncrRefCount(nv);
	    TclSetDuplicateObj(aPtr, nv);
	    Tcl_DecrRefCount(nv);
	    TclDiscard(c);
	    return TCL_OK;
	}
    }
    if (wPtr != NULL && interp != NULL && !TclTypedIsCommand(aPtr)
	    && TclIsWordsValue(aPtr)) {
	/* des mots source complétés restent des mots */
	TclType *wt = NULL;
	Tcl_Obj *nw;

	(void) TclAnnotInfo(aPtr, NULL, &wt, NULL, NULL);
	nw = TclNewAnnotated(interp, wt, -1, wPtr);
	Tcl_IncrRefCount(nw);
	TclSetDuplicateObj(aPtr, nw);
	Tcl_DecrRefCount(nw);
	return TCL_OK;
    }
    if (wPtr != NULL && interp != NULL && TclTypedCommandKind(aPtr) == 's') {
	/* 13 décembre : un appel /s complété devient ses mots (/words) */
	TclType *ct = NULL;
	const TclType *root;
	int wi;

	(void) TclAnnotInfo(aPtr, NULL, &ct, NULL, NULL);
	root = TclTypeSumRoot(ct);
	wi = (int) TclTypeFieldIndex(root, "words");
	if (wi >= 0) {
	    Tcl_Obj *nw = TclNewAnnotated(interp, (TclType *) root, wi, wPtr);

	    Tcl_IncrRefCount(nw);
	    TclSetDuplicateObj(aPtr, nw);
	    Tcl_DecrRefCount(nw);
	    return TCL_OK;
	}
    }
    if (wPtr != NULL && interp != NULL && TclTypedIsCommand(aPtr)) {
	TclType *ct = NULL;
	int cv = -1;
	const TclType *root;

	if (TclAnnotInfo(aPtr, NULL, &ct, &cv, NULL) == 1 && ct != NULL) {
	    root = TclTypeSumRoot(ct);
	    if (cv < 0 && ct->variantOf != NULL) {
		cv = (int) ct->variantIdx;
	    }
	    if (root != NULL && cv >= 0 && cv < root->nfields
		    && root->fields[cv].type != NULL
		    && root->fields[cv].type->kind == TCLT_LIST) {
		Tcl_Obj *n = TclNewAnnotated(interp, (TclType *) root, cv,
			wPtr);

		Tcl_IncrRefCount(n);
		TclSetDuplicateObj(aPtr, n);
		Tcl_DecrRefCount(n);
		return TCL_OK;
	    }
	}
    }

    /*
     * Règle « une modification est un calcul » : le résultat est une valeur
     * ordinaire. Une variable sous contrat la retype au rangement
     * (TclTypedVarPrepareWrite) ; une variable sans contrat garde le
     * résultat brut, comme pour expr.
     */
    TclSetDuplicateObj(aPtr, wPtr);
    if (wPtr != NULL) {
	return TCL_OK;
    }

    if (TclAnnotResolve(interp, aPtr, NULL, &status, &tp, &variant,
	    &content) != TCL_OK) {
	return TCL_ERROR;
    }
    if (status == TCLA_TYPED || status == TCLA_RAW) {
	variant = -1;
	if (TclTypeValidate(interp, tp, wPtr, -1, &variant) != TCL_OK) {
	    return TCL_ERROR;
	}
	nPtr = TclNewAnnotated(interp, tp, variant, wPtr);
	{
	    Tcl_Obj *ot, *on;

	    TclAnnotSplitT(TCL_ANNOT_S(aPtr), &ot, &on);
	    if (on != NULL) {
		keepNotes = on;
	    }
	}
    } else {
	nPtr = TclAnnotMake(Tcl_DuplicateObj(wPtr),
		TCL_ANNOT_S(aPtr));
    }
    newV = TCL_ANNOT_SLOT(nPtr);
    newT = TCL_ANNOT_S(nPtr);
    if (keepNotes != NULL) {
	newT = TclAnnotStateObj(newT, keepNotes);	/* les notes suivent la valeur */
    }
    oldV = TCL_ANNOT_SLOT(aPtr);
    oldT = TCL_ANNOT_S(aPtr);
    Tcl_IncrRefCount(newV);
    Tcl_IncrRefCount(newT);
    TCL_ANNOT_IR_SET(&aPtr->internalRep, newV, newT);
    Tcl_DecrRefCount(oldV);
    Tcl_DecrRefCount(oldT);
    TclInvalidateStringRep(aPtr);
    Tcl_BounceRefCount(nPtr);
    return TCL_OK;
}

/* Copie privée de la vue liste de A (un scalaire devient {V}). */
static Tcl_Obj *
AnnotListCopy(Tcl_Interp *interp, Tcl_Obj *aPtr)
{
    Tcl_Obj *v;

    if (AnnotListView(interp, aPtr, &v)) {
	return Tcl_DuplicateObj(v);
    }
    return Tcl_NewListObj(1, &v);
}

/*
 * v16m : l'élément reçu par lset, linsert, lreplace sur une liste typée porte
 * peut-être une annotation en attente ({double}2.5) : la commande reçoit le
 * mot, elle la résout (la variante d'une liste de sommes compte). Rend une
 * référence possédée, ou NULL (erreur dans interp).
 */
static Tcl_Obj *
SettleElement(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Obj *valueObj)
{
    TclType *ltp = NULL;
    const TclType *ctx = NULL;
    Tcl_Obj *res = NULL;

    Tcl_Obj *lab;

    if (interp == NULL || !TclAnnotHasFresh(valueObj)) {
	Tcl_IncrRefCount(valueObj);
	return valueObj;
    }
    lab = TclAnnotLabelOf(valueObj);
    if (lab != NULL) {
	/* {s:}abc : l'étiquette est lue plus loin (variante de l'élément) */
	Tcl_DecrRefCount(lab);
	Tcl_IncrRefCount(valueObj);
	return valueObj;
    }
    if (TclAnnotInfo(aPtr, NULL, &ltp, NULL, NULL) == 1 && ltp != NULL
	    && ltp->kind == TCLT_LIST && ltp->elem != NULL
	    && ltp->elem->kind == TCLT_SUM) {
	ctx = ltp->elem;
    }
    if (TclAnnotSettle(interp, valueObj, ctx, TCLA_SETTLE_DATA, &res)
	    != TCL_OK) {
	return NULL;
    }
    Tcl_IncrRefCount(res);
    return res;
}

int
TclAnnotListReplace(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Size first,
	Tcl_Size numToDelete, Tcl_Size numToInsert, Tcl_Obj *const insertObjs[])
{
    Tcl_Obj *w, *ins = NULL, **iv;
    Tcl_Size k;
    int rc;
    /* 13 décembre : un appel construit (command/l) garde les têtes de ses
     * mots ; une donnée typée refuse une préposition */
    int isCall = (interp != NULL && TclTypedIsCommand(aPtr));
    int isWords = (interp != NULL && TclIsWordsValue(aPtr));
    Tcl_Obj *src = NULL;

    if (isCall && TclCommandListForm(interp, aPtr) != TCL_OK) {
	return TCL_ERROR;		/* /e, ou un /s de plusieurs commandes */
    }
    w = AnnotListCopy(interp, aPtr);

    if (isWords) {
	/* 13 décembre : des mots source : un argument est un mot-valeur,
	 * protégé ; {words}X le source X */
	src = Tcl_NewListObj(0, NULL);
	Tcl_IncrRefCount(src);
	for (k = 0; k < numToInsert; k++) {
	    Tcl_ListObjAppendElement(NULL, src, TclWordsSourceOf(insertObjs[k]));
	}
	Tcl_ListObjGetElements(NULL, src, &k, &iv);
	insertObjs = iv;
	isCall = 1;			/* ni contrôle de donnée, ni lecture */
    }
    for (k = 0; k < numToInsert && interp != NULL && !isCall; k++) {
	if (TclAnnotCheckDataWord(interp, insertObjs[k]) != TCL_OK) {
	    TclDiscard(w);		/* linsert $L 0 {~}x, L typée */
	    return TCL_ERROR;
	}
    }
    Tcl_IncrRefCount(w);
    for (k = 0; k < numToInsert && interp != NULL && !isCall; k++) {
	if (TclAnnotHasFresh(insertObjs[k])) {
	    break;
	}
    }
    if (isCall) {
	k = numToInsert;		/* les mots tels quels */
    }
    if (interp != NULL && k < numToInsert) {
	ins = Tcl_NewListObj(0, NULL);
	Tcl_IncrRefCount(ins);
	for (k = 0; k < numToInsert; k++) {
	    Tcl_Obj *e = SettleElement(interp, aPtr, insertObjs[k]);

	    if (e == NULL) {
		Tcl_DecrRefCount(ins);
		Tcl_DecrRefCount(w);
		return TCL_ERROR;
	    }
	    Tcl_ListObjAppendElement(NULL, ins, e);
	    Tcl_DecrRefCount(e);
	}
	Tcl_ListObjGetElements(NULL, ins, &k, &iv);
	insertObjs = iv;
    }
    rc = Tcl_ListObjReplace(interp, w, first, numToDelete, numToInsert,
	    insertObjs);
    if (ins != NULL) {
	Tcl_DecrRefCount(ins);
    }
    if (src != NULL) {
	Tcl_DecrRefCount(src);
    }
    if (rc == TCL_OK && isCall && !isWords) {
	rc = TclAnnotCheckCallRection(interp, w);
    }
    if (rc == TCL_OK) {
	rc = TclAnnotSetContent(interp, aPtr, w);
    }
    Tcl_DecrRefCount(w);
    return rc;
}

/*
 * 23/11 : remplacer sur place le contenu d'une valeur annotée que personne
 * d'autre ne tient (l'écriture d'un bit, TclBitsSetInPlace). 1 si fait.
 */
int
TclAnnotSwapContent(Tcl_Obj *a, Tcl_Obj *v)
{
    Tcl_Obj *old;
    TclAnnotView av_[1];

    if (!TclIsAnnotated(a) || Tcl_IsShared(a)) {
	return 0;
    }
    if (a->typePtr == &tclAnnotatedObjType
	    && TCL_ANNOT_V(a)->typePtr == &tclTypedObjType
	    && TclAnnotGetView(a, av_)->v != TCL_ANNOT_V(a)) {
	/* Annot(Typé(V)), typée et notée : le contenu est celui de
	 * l'enveloppe intérieure */
	Tcl_Obj *inner = TCL_ANNOT_V(a);

	if (Tcl_IsShared(inner) || !TclAnnotSwapContent(inner, v)) {
	    return 0;
	}
	TclInvalidateStringRep(a);
	return 1;
    }
    old = TCL_ANNOT_SLOT(a);
    Tcl_IncrRefCount(v);
    TCL_ANNOT_IR_SETV(&a->internalRep, v);
    if (old != NULL) {
	Tcl_DecrRefCount(old);
    }
    TclInvalidateStringRep(a);
    return 1;
}

/* Convention des setElementProc (TclLsetList et [lset] ajoutent la
 * référence ; INST_LSET_FLAT et lpop aussi, avec chemins-modification ou
 * lset-reference.patch) : une copie SANS référence propre ; NULL en cas
 * d'erreur. */
Tcl_Obj *
TclAnnotListSetElement(Tcl_Interp *interp, Tcl_Obj *aPtr, Tcl_Size indexCount,
	Tcl_Obj *const indexArray[], Tcl_Obj *valueObj)
{
    Tcl_Obj *w, *r, *target, *tagged = NULL, *settled;
    int rc;
    TclType *ltp = NULL;

    if (interp != NULL && (TclTypedIsCommand(aPtr)
	    || TclIsWordsValue(aPtr))) {
	/* 13 décembre : lset dans un appel construit (command/l) : le mot
	 * garde sa tête, la rection du verbe est vérifiée ; dans des mots
	 * source, la valeur devient un mot-valeur protégé */
	Tcl_Obj *cw, *cr, *ct, *sv = NULL;
	int words = TclIsWordsValue(aPtr);

	if (TclTypedIsCommand(aPtr)
		&& TclCommandListForm(interp, aPtr) != TCL_OK) {
	    return NULL;
	}
	cw = AnnotListCopy(interp, aPtr);

	if (words) {
	    sv = TclWordsSourceOf(valueObj);
	    Tcl_IncrRefCount(sv);
	    valueObj = sv;
	}
	Tcl_IncrRefCount(cw);
	cr = TclLsetFlat(interp, cw, indexCount, indexArray, valueObj);
	Tcl_DecrRefCount(cw);
	if (sv != NULL) {
	    Tcl_DecrRefCount(sv);
	}
	if (cr == NULL) {
	    return NULL;
	}
	if (!words && TclAnnotCheckCallRection(interp, cr) != TCL_OK) {
	    Tcl_DecrRefCount(cr);
	    return NULL;
	}
	ct = Tcl_DuplicateObj(aPtr);
	rc = TclAnnotSetContent(interp, ct, cr);
	Tcl_DecrRefCount(cr);
	if (rc != TCL_OK) {
	    Tcl_BounceRefCount(ct);
	    return NULL;
	}
	return ct;
    }
    if (interp != NULL && TclAnnotCheckDataWord(interp, valueObj) != TCL_OK) {
	return NULL;			/* lset L 0 {~}x, L typée */
    }

    /*
     * 23/11 : lset L i v, d'une liste typée que seule la variable tient
     * (INST_LSET_FLAT a rendu la référence de la pile), d'éléments simples
     * (entiers, flottants) : l'élément est vérifié seul, puis écrit sur place
     * (en cases, ou dans la liste). Le contrat ne peut pas refuser le
     * résultat : il est du même type, élément vérifié. Avant : une copie de
     * la liste, puis sa revalidation entière, à chaque lset (O(n²) pour une
     * boucle).
     */
    if (valueObj != NULL && indexCount == 1 && !Tcl_IsShared(aPtr)
	    && TclIsAnnotated(aPtr) && !TclIsAnnotated(valueObj)
	    && TclAnnotIsSettled(aPtr)
	    && TclAnnotInfo(aPtr, &w, &ltp, NULL, NULL) == 1
	    && ltp->kind == TCLT_LIST && ltp->elem != NULL
	    && (ltp->elem->kind == TCLT_INT || ltp->elem->kind == TCLT_DOUBLE)
	    && !Tcl_IsShared(w)
	    && TclTypeValidate(NULL, ltp->elem, valueObj, -1, NULL) == TCL_OK) {
	Tcl_Size ne, ix;

	if (Tcl_ListObjLength(NULL, w, &ne) == TCL_OK
		&& Tcl_GetIntForIndex(NULL, indexArray[0], ne - 1, &ix)
			== TCL_OK
		&& ix >= 0 && ix < ne) {
	    int done = 0;

	    if (TclIsCompact(w)) {
		done = TclCompactWriteScalar(w, ix, 0, NULL, valueObj);
	    } else if (w->typePtr == &tclListType) {
		done = (TclListObjSetElement(NULL, w, ix, valueObj) == TCL_OK);
	    }
	    if (done) {
		TclInvalidateStringRep(w);
		TclInvalidateStringRep(aPtr);
		return aPtr;
	    }
	}
    }
    settled = NULL;
    if (valueObj != NULL) {		/* lpop : NULL, un élément retiré */
	settled = SettleElement(interp, aPtr, valueObj);	/* v16m */
	if (settled == NULL) {
	    return NULL;
	}
	valueObj = settled;
    }
    w = AnnotListCopy(interp, aPtr);
    Tcl_IncrRefCount(w);
    if (indexCount > 1 && TclIsCompact(w)) {
	/*
	 * lset L i j... d'une liste en cases : TclLsetFlat garde l'élément i
	 * (pris dans la liste des éléments fabriquée à la demande) puis
	 * remplace l'élément de la liste, ce qui la convertit et libère cette
	 * liste avec l'élément. On part donc d'une liste ordinaire ; le
	 * résultat est remis en cases au rangement (TclAnnotSetContent).
	 */
	Tcl_Obj **ev, *pl;
	Tcl_Size ne;

	if (Tcl_ListObjGetElements(interp, w, &ne, &ev) != TCL_OK) {
	    Tcl_DecrRefCount(w);
	    if (settled != NULL) {Tcl_DecrRefCount(settled);}
	    return NULL;
	}
	pl = Tcl_NewListObj(ne, ev);
	Tcl_IncrRefCount(pl);
	Tcl_DecrRefCount(w);
	w = pl;
    }
    if (indexCount == 1 && TclAnnotInfo(aPtr, NULL, &ltp, NULL, NULL) == 1
	    && ltp->kind == TCLT_LIST && ltp->elem != NULL
	    && ltp->elem->kind == TCLT_SUM && !TclIsAnnotated(valueObj)) {
	/*
	 * Liste de sommes : la variante de l'élément remplacé départage des
	 * variantes également strictes (comme set L(0) 4, ou set v 8).
	 */
	Tcl_Obj **ev;
	Tcl_Size ne, ix;
	int cur, chosen = -1;

	if (Tcl_ListObjGetElements(NULL, w, &ne, &ev) == TCL_OK
		&& Tcl_GetIntForIndex(NULL, indexArray[0], ne - 1, &ix) == TCL_OK
		&& ix >= 0 && ix < ne
		&& (cur = TclTypeSumCurrent(ltp->elem, ev[ix])) >= 0
		&& TclTypeValidate(NULL, ltp->elem, valueObj, -2 - cur, &chosen)
			== TCL_OK
		&& TclTypeSumNeedsTag(ltp->elem, valueObj, chosen)) {
	    Tcl_Obj *c = Tcl_DuplicateObj(valueObj);

	    tagged = TclNewAnnotated(interp, ltp->elem, chosen, c);
	    TclDiscard(c);
	    Tcl_IncrRefCount(tagged);
	    valueObj = tagged;
	}
    }
    r = TclLsetFlat(interp, w, indexCount, indexArray, valueObj);
    if (tagged != NULL) {
	Tcl_DecrRefCount(tagged);
    }
    if (r == NULL) {
	Tcl_DecrRefCount(w);
	if (settled != NULL) {Tcl_DecrRefCount(settled);}
	return NULL;
    }
    /* Jamais en place : la valeur d'une variable sous contrat doit rester
     * intacte si le contrat refuse le résultat au rangement. */
    target = Tcl_DuplicateObj(aPtr);
    rc = TclAnnotSetContent(interp, target, r);
    Tcl_DecrRefCount(r);			/* la référence de TclLsetFlat */
    Tcl_DecrRefCount(w);
    if (settled != NULL) {Tcl_DecrRefCount(settled);}
    if (rc != TCL_OK) {
	if (target != aPtr) {
	    Tcl_BounceRefCount(target);
	}
	return NULL;
    }
    return target;			/* refcount 0 : l'appelant le compte */
}

int
TclAnnotListIn(Tcl_Interp *interp, Tcl_Obj *valuePtr, Tcl_Obj *aPtr, int *resPtr)
{
    Tcl_Obj **elv;
    Tcl_Size n, i, l1;
    const char *s1 = Tcl_GetStringFromObj(valuePtr, &l1);

    if (TclAnnotListGetElements(interp, aPtr, &n, &elv) != TCL_OK) {
	return TCL_ERROR;
    }
    *resPtr = 0;
    for (i = 0; i < n && !*resPtr; i++) {
	Tcl_Size l2;
	const char *s2 = Tcl_GetStringFromObj(elv[i], &l2);

	*resPtr = (l1 == l2 && memcmp(s1, s2, l1) == 0);
    }
    return TCL_OK;
}
#endif /* TCL_OBJTYPE_V2 */

/*
 * Un produit dont un champ (ou le champ d'un champ) est une liste qui peut
 * être en cases : list($n).pointC dans polyC. Calculé une fois par type.
 */
static int
ProductHasCompactable(TclType *tp, int depth)
{
    Tcl_Size i;
    int r = -1;

    if (tp->compactFields != 0) {
	return tp->compactFields > 0;
    }
    if (depth > 16) {
	return 0;
    }
    tp->compactFields = -1;		/* type récursif : pas de boucle */
    for (i = 0; i < tp->nfields && r < 0; i++) {
	TclType *ft = tp->fields[i].type;

	if (ft == NULL) {
	    continue;
	}
	if ((ft->kind == TCLT_LIST && ft->elem != NULL
		&& TclCompactLayoutOf(ft->elem) != NULL)
		|| (ft->kind == TCLT_PRODUCT
		&& ProductHasCompactable(ft, depth + 1))) {
	    r = 1;
	}
    }
    tp->compactFields = r;
    return r > 0;
}

/*
 * Contenu (objet neuf) d'un produit dont les champs listes sont mis en
 * cases, ou NULL si rien ne change. Le texte du produit est gardé quand
 * celui de chaque champ l'est (pas de normalisation).
 */
static Tcl_Obj *
CompactFields(TclType *tp, Tcl_Obj *content, int depth)
{
    Tcl_Obj **ev, **nev = NULL, *out;
    Tcl_Size n, i;
    int keep = (content->bytes != NULL);

    if (tp->kind != TCLT_PRODUCT || depth > 16
	    || !ProductHasCompactable(tp, 0)
	    || TclIsAnnotated(content)
	    || Tcl_ListObjGetElements(NULL, content, &n, &ev) != TCL_OK
	    || n > tp->nfields) {
	return NULL;
    }
    for (i = 0; i < n; i++) {
	TclType *ft = tp->fields[i].type;
	Tcl_Obj *nv = NULL;

	if (ft == NULL || TclIsAnnotated(ev[i])) {
	    continue;
	}
	if (ft->kind == TCLT_LIST) {
	    nv = TclCompactFrom(ft, ev[i]);
	} else if (ft->kind == TCLT_PRODUCT) {
	    nv = CompactFields(ft, ev[i], depth + 1);
	}
	if (nv == NULL) {
	    continue;
	}
	if (nev == NULL) {
	    nev = (Tcl_Obj **) Tcl_Alloc((size_t) n * sizeof(Tcl_Obj *));
	    memcpy(nev, ev, (size_t) n * sizeof(Tcl_Obj *));
	}
	if (nv->bytes == NULL) {
	    keep = 0;			/* champ normalisé */
	}
	nev[i] = nv;
    }
    if (nev == NULL) {
	return NULL;
    }
    out = Tcl_NewListObj(n, nev);
    Tcl_Free(nev);
    if (keep) {
	TclInvalidateStringRep(out);
	Tcl_InitStringRep(out, content->bytes, content->length);	/* EIAS */
    }
    return out;
}

/* Contenu en cases pour un nouveau A de type tp, ou NULL. */
static Tcl_Obj *
CompactContent(TclType *tp, Tcl_Obj *content)
{
    if (tp->kind == TCLT_LIST) {
	return TclCompactFrom(tp, content);
    }
    if (tp->kind == TCLT_PRODUCT && tp->compactFields >= 0) {
	return CompactFields(tp, content, 0);
    }
    return NULL;
}

/*
 * Normalisation à la construction (v17a) : un int ou un double validé prend
 * son écriture canonique, comme le fait expr (INST_TRY_CVT_TO_NUMERIC :
 * « expr {0001} » rend « 1 ») : 0x10 -> 16, " 3 " -> 3, 2e1 -> 20.0,
 * 1 (double) -> 1.0. Dans une liste, un dict (les valeurs), un produit,
 * une somme, élément par élément. Rend un objet neuf (compte 0), ou NULL si
 * rien ne change. Une string n'est jamais touchée ; un bitarray non plus
 * (son écriture lui est propre) ; les clés d'un dict non plus (normaliser
 * une clé changerait son identité).
 */
static int
NormNeeded(TclType *tp, int depth)
{
    Tcl_Size i;

    if (tp == NULL || depth > 8) {
	return tp != NULL;		/* type récursif : on regarde la valeur */
    }
    switch (tp->kind) {
    case TCLT_INT:
	return tp->bitWidth == 0;
    case TCLT_DOUBLE:
	return 1;
    case TCLT_LIST:
    case TCLT_DICT:
	return NormNeeded(tp->elem, depth + 1);
    case TCLT_PRODUCT:
    case TCLT_SUM:
	for (i = 0; i < tp->nfields; i++) {
	    if (NormNeeded(tp->fields[i].type, depth + 1)) {
		return 1;
	    }
	}
	return 0;
    default:
	return 0;
    }
}

/* Une suite d'éléments, chacun du type de son rang (types[i]) ou de elem. */
static Tcl_Obj *
NormElems(Tcl_Size n, Tcl_Obj *const *ev, TclType *elem, TclTypeField *fields,
	Tcl_Size stride)
{
    Tcl_Obj **nev = NULL;
    Tcl_Size i;

    for (i = 0; i < n; i++) {
	TclType *t;
	Tcl_Obj *r;

	if (fields == NULL && stride != 2 && i > 0 && ev[i] == ev[i - 1]) {
	    /* le même objet que le précédent (lrepeat, type repeat) : le
	     * même résultat */
	    if (nev != NULL) {
		nev[i] = nev[i - 1];
	    }
	    continue;
	}
	t = (fields != NULL) ? fields[i].type
		: ((stride == 2 && (i % 2) == 0) ? NULL : elem);
	r = (t != NULL) ? TclTypeNormContent(t, -1, ev[i]) : NULL;

	if (r != NULL) {
	    if (nev == NULL) {
		Tcl_Size j;

		nev = (Tcl_Obj **) Tcl_Alloc(n * sizeof(Tcl_Obj *));
		for (j = 0; j < n; j++) {
		    nev[j] = ev[j];
		}
	    }
	    nev[i] = r;
	}
    }
    if (nev == NULL) {
	return NULL;
    }
    {
	Tcl_Obj *out = Tcl_NewListObj(n, nev);

	Tcl_Free(nev);
	return out;
    }
}

/*
 * 23/11 : textes sûrement canoniques, reconnus sans les refaire (avant :
 * Tcl_PrintDouble à chaque valeur typée lue d'un texte, 13 % d'un appel
 * {double}a). Un double écrit d.ddd avec au plus 15 chiffres significatifs
 * est son propre texte le plus court (DBL_DIG) ; Tcl l'écrit sans exposant
 * de 1e-4 à 1e16. Dans le doute : 0, et l'on compare au texte refait.
 */
static int
CanonIntText(const char *p)
{
    const char *q;
    int neg = (*p == '-');

    if (neg) {
	p++;
    }
    if (*p == '0') {
	return p[1] == '\0' && !neg;
    }
    for (q = p; *q >= '0' && *q <= '9'; q++) {
    }
    return q > p && *q == '\0' && q - p <= 18;
}

static int
CanonDoubleText(const char *p)
{
    const char *ip, *fp, *q;
    int nint, nfrac, lead = 0, sig;

    if (*p == '-') {
	p++;
    }
    ip = p;
    if (*p == '0') {
	p++;
    } else {
	while (*p >= '0' && *p <= '9') {
	    p++;
	}
    }
    nint = (int) (p - ip);
    if (nint == 0 || nint > 15 || *p != '.') {
	return 0;
    }
    fp = ++p;
    while (*p >= '0' && *p <= '9') {
	p++;
    }
    if (*p != '\0') {
	return 0;
    }
    nfrac = (int) (p - fp);
    if (nfrac == 0) {
	return 0;
    }
    if (nfrac == 1 && fp[0] == '0') {
	return 1;				/* n.0 */
    }
    if (p[-1] == '0') {
	return 0;				/* zéro final : 1.10 */
    }
    if (nint == 1 && ip[0] == '0') {
	for (q = fp; *q == '0'; q++) {
	    lead++;
	}
	if (lead > 3) {
	    return 0;				/* 1e-5 */
	}
	sig = nfrac - lead;
    } else {
	sig = nint + nfrac;
    }
    return sig <= 15;
}

Tcl_Obj *
TclTypeNormContent(TclType *tp, int variant, Tcl_Obj *v)
{
    Tcl_Size n;
    Tcl_Obj **ev;

    if (tp == NULL || v == NULL) {
	return NULL;
    }
    if (TclIsAnnotated(v)) {
	/* v18k : un élément noté (notes seules, ou du même type) prend aussi
	 * l'écriture canonique ; ses notes restent */
	TclAnnotView vv_[1], *vv = TclAnnotGetView(v, vv_);
	Tcl_Obj *nc;

	if (vv->n == NULL || (vv->t != NULL && !(TclAnnotIsTypeRef(vv->t)
		&& TYPEREF_TP(vv->t) == tp))
		|| TclIsAnnotated(vv->v)) {
	    return NULL;
	}
	nc = TclTypeNormContent(tp, variant, vv->v);
	if (nc == NULL) {
	    return NULL;
	}
	return TclAnnotMake(nc, TclAnnotStateObj(vv->t, vv->n));
    }
    switch (tp->kind) {
    case TCLT_INT: {
	Tcl_WideInt w;
	Tcl_Obj *r;

	char buf[32];

	if (tp->bitWidth != 0 || v->bytes == NULL || CanonIntText(v->bytes)
		|| Tcl_GetWideIntFromObj(NULL, v, &w) != TCL_OK) {
	    return NULL;		/* sans texte, canonique, ou grand entier */
	}
	snprintf(buf, sizeof(buf), "%" TCL_LL_MODIFIER "d", (long long) w);
	if (strcmp(buf, v->bytes) == 0) {
	    return NULL;		/* déjà canonique : rien à allouer */
	}
	r = Tcl_NewWideIntObj(w);
	return r;
    }
    case TCLT_DOUBLE: {
	double d;
	Tcl_Obj *r;

	char buf[TCL_DOUBLE_SPACE];

	if (v->bytes == NULL && (TclHasInternalRep(v, &tclIntType)
		|| TclHasInternalRep(v, &tclBignumType))
		&& Tcl_GetDoubleFromObj(NULL, v, &d) == TCL_OK) {
	    /* v18k : un entier sans texte (expr) : sa chaîne serait 7, un
	     * double s'écrit 7.0 */
	    return Tcl_NewDoubleObj(d);
	}
	if (v->bytes == NULL || CanonDoubleText(v->bytes)
		|| Tcl_GetDoubleFromObj(NULL, v, &d) != TCL_OK) {
	    return NULL;
	}
	Tcl_PrintDouble(NULL, d, buf);
	if (strcmp(buf, v->bytes) == 0) {
	    return NULL;
	}
	r = Tcl_NewDoubleObj(d);
	return r;
    }
    case TCLT_LIST:
	if (!NormNeeded(tp->elem, 0)
		|| TclListObjGetElements(NULL, v, &n, &ev) != TCL_OK) {
	    return NULL;
	}
	return NormElems(n, ev, tp->elem, NULL, 1);
    case TCLT_DICT:
	if (!NormNeeded(tp->elem, 0)
		|| TclListObjGetElements(NULL, v, &n, &ev) != TCL_OK
		|| (n % 2) != 0) {
	    return NULL;
	}
	return NormElems(n, ev, tp->elem, NULL, 2);
    case TCLT_PRODUCT:
	if (!NormNeeded(tp, 0)
		|| TclListObjGetElements(NULL, v, &n, &ev) != TCL_OK
		|| n != tp->nfields) {
	    return NULL;
	}
	return NormElems(n, ev, NULL, tp->fields, 1);
    case TCLT_SUM: {
	TclType *vt;
	Tcl_Obj *r, *pair[2];

	if (variant < 0 && TclTypeIsNumUnion(tp)) {
	    /* v17b : élément d'une liste, champ... : le nombre de Tcl dit
	     * lui-même son alternative */
	    void *cd;
	    int nt;

	    if (v->bytes == NULL
		    || Tcl_GetNumberFromObj(NULL, v, &cd, &nt) != TCL_OK) {
		return NULL;
	    }
	    if (nt == TCL_NUMBER_DOUBLE) {
		variant = (tp->fields[0].type->kind == TCLT_DOUBLE) ? 0 : 1;
	    } else if (nt == TCL_NUMBER_INT) {
		variant = (tp->fields[0].type->kind == TCLT_INT) ? 0 : 1;
	    } else {
		return NULL;		/* grand entier, NaN */
	    }
	}
	if (variant < 0 || variant >= tp->nfields
		|| (vt = tp->fields[variant].type) == NULL
		|| !NormNeeded(vt, 0)) {
	    return NULL;
	}
	if (tp->sumMode == TCLT_SUM_UNION || !TclSumTagged(tp)) {
	    /* une union ; v17z : une somme, sa charge seule */
	    return TclTypeNormContent(vt, -1, v);
	}
	if (tp->binTag != NULL
		|| TclListObjGetElements(NULL, v, &n, &ev) != TCL_OK || n != 2
		|| (r = TclTypeNormContent(vt, -1, ev[1])) == NULL) {
	    return NULL;
	}
	pair[0] = ev[0];
	pair[1] = r;
	return Tcl_NewListObj(2, pair);
    }
    default:
	return NULL;
    }
}

/* v17a : la normalisation, pour qui ajoute en place (lappend sous
 * contrat) : un objet neuf (compte 0) ou NULL si rien ne change. */
Tcl_Obj *
TclTypeNormalizeContent(TclType *tp, Tcl_Obj *v)
{
    return TclTypeNormContent(tp, -1, v);
}

/*
 * Valeur typée : V = copie privée du contenu (conserve sa représentation
 * interne), T résolu. variant = -1 sauf pour une somme.
 */
Tcl_Obj *
TclNewAnnotated(Tcl_Interp *interp, TclType *tp, int variant,
	Tcl_Obj *content)
{
    Tcl_Obj *cv;

    if (tp->variantOf != NULL && tp->variantIdx < tp->nfields
	    && tp->fields[tp->variantIdx].type != NULL
	    && tp->fields[tp->variantIdx].type->variantOf != NULL
	    && !TclIsAnnotated(content)) {
	/* v18b : S/v/w : la charge est une valeur de W/w, elle garde sa
	 * variante (une valeur de S/v/w reste S/v/w sous le type S) */
	TclType *pt = tp->fields[tp->variantIdx].type;
	Tcl_Obj *pc = TclNewAnnotated(interp, pt->variantOf,
		(int) pt->variantIdx, content), *r;

	Tcl_IncrRefCount(pc);
	r = TclAnnotMake(pc, TclAnnotTypeRefObj(interp, tp, variant));
	Tcl_DecrRefCount(pc);
	return r;
    }
    cv = CompactContent(tp, content);

    return TclAnnotMake(cv != NULL ? cv : Tcl_DuplicateObj(content),
	    TclAnnotTypeRefObj(interp, tp, variant));
}

/*
 * Idem, en PARTAGEANT le contenu (lecture d'une partie : le champ d'un
 * produit, l'élément d'une liste). Une valeur est immuable ; qui la modifie
 * travaille sur une copie (TclIncrObj, TclAnnotSetContent) : le partage
 * évite une copie par lecture.
 */
Tcl_Obj *
TclNewAnnotatedShared(Tcl_Interp *interp, TclType *tp, int variant,
	Tcl_Obj *content)
{
    return TclAnnotMake(content, TclAnnotTypeRefObj(interp, tp, variant));
}

/*
 * Pour les codecs en C (type binary decode) : la référence de type, à
 * garder pour une série de valeurs, et une valeur typée qui PREND le contenu
 * (pas de copie ; le contenu doit être neuf, sans autre propriétaire).
 */
Tcl_Obj *
TclTypeRefFor(Tcl_Interp *interp, TclType *tp, int variant)
{
    return TclAnnotTypeRefObj(interp, tp, variant);
}

Tcl_Obj *
TclNewAnnotatedOwn(Tcl_Obj *content, Tcl_Obj *typeRef)
{
    TclType *tp = TclAnnotIsTypeRef(typeRef)
	    ? TYPEREF_TP(typeRef) : NULL;
    Tcl_Obj *cv = (tp != NULL) ? CompactContent(tp, content) : NULL;

    if (cv != NULL) {
	TclDiscard(content);		/* le contenu neuf est remplacé */
	return TclAnnotMake(cv, typeRef);
    }
    return TclAnnotMake(content, typeRef);
}

/*
 * v16l : une étiquette {nom:} (annotation locale finie par « : ») nomme un
 * champ d'un produit ou une variante d'une somme, lue par le constructeur.
 * Rend l'indice du champ ou de la variante, ou -1 si le texte n'est pas une
 * étiquette de tp.
 */
Tcl_Size
TclAnnotLabelIndex(const TclType *tp, const char *text)
{
    size_t len = strlen(text);
    char buf[256];

    if (tp == NULL || !TclLabelIs(text, len) || len > sizeof(buf)) {
	return -1;
    }
    {
	/* v18b : {/some/celsius}, une chaîne : la variante de tp est le
	 * premier membre (la suite restreint sa charge) */
	const char *sl = (const char *) memchr(text + 1, '/', len - 1);

	if (sl != NULL) {
	    len = sl - text;
	}
    }
    memcpy(buf, text + 1, len - 1);	/* {/nom} : le nom suit la barre */
    buf[len - 1] = '\0';
    {
	Tcl_Size i = TclTypeFieldIndex(tp, buf);

	if (i < 0 && tp->kind == TCLT_SUM) {
	    /* v16w : {none:} nomme aussi une variante littérale */
	    for (i = 0; i < tp->nfields; i++) {
		if (tp->fields[i].type == NULL && tp->fields[i].literal
			&& strcmp(Tcl_GetString(tp->fields[i].literal), buf)
			== 0) {
		    return i;
		}
	    }
	    return -1;
	}
	return i;
    }
}

/*
 * 12 décembre : une tête nue {nom} là où un type est attendu (tp) nomme
 * d'abord un membre de tp : un champ d'un produit, une variante d'une
 * somme, comme {/nom}. Un type global du même nom ne l'emporte pas ; s'il
 * désigne autre chose que le type de ce membre, c'est une erreur qui
 * demande {/nom}.
 * Rend TCL_OK avec *idxPtr = l'indice du membre, ou -1 si nom n'en est pas
 * un ; TCL_ERROR (message posé) en cas d'ambiguïté.
 */
int
TclAnnotBareMember(Tcl_Interp *interp, const TclType *tp, const char *text,
	Tcl_Size *idxPtr)
{
    Tcl_Size len = strlen(text), idx, k;
    char buf[258];
    const TclType *mt;
    TclType *gt;
    Tcl_Obj *saved;

    *idxPtr = -1;
    if (tp == NULL || (tp->kind != TCLT_PRODUCT && tp->kind != TCLT_SUM)
	    || len == 0 || len > 255) {
	return TCL_OK;
    }
    for (k = 0; k < len; k++) {		/* un nom simple seulement */
	if (!(isalnum(UCHAR(text[k])) || text[k] == '_'
		|| (text[k] & 0x80))) {
	    return TCL_OK;
	}
    }
    buf[0] = '/';
    memcpy(buf + 1, text, len + 1);
    idx = TclAnnotLabelIndex(tp, buf);
    if (idx < 0) {
	return TCL_OK;
    }
    mt = tp->fields[idx].type;
    if (interp != NULL) {
	saved = Tcl_GetObjResult(interp);
	Tcl_IncrRefCount(saved);
	gt = TclTypeParse(interp, text, len);
	Tcl_SetObjResult(interp, saved);
	Tcl_DecrRefCount(saved);
	if (gt != NULL && gt != mt) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "{%s} names both the %s \"%s\" of %s and a type: "
		    "write {/%s} for the %s",
		    text, tp->kind == TCLT_SUM ? "variant" : "field", text,
		    tp->name, text,
		    tp->kind == TCLT_SUM ? "variant" : "field"));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "LABEL", "AMBIGUOUS",
		    (char *) NULL);
	    return TCL_ERROR;
	}
	/* une famille du même nom (elf(n)) n'est pas un type sans ses
	 * paramètres : TclTypeParse échoue, pas d'ambiguïté */
    }
    *idxPtr = idx;
    return TCL_OK;
}
