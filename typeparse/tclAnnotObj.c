/*
 * tclAnnotObj.c --
 *
 *	L'objet annoté A = (V, T), spécification §6 et §7.
 *
 *	  A.internalRep.twoPtrValue.ptr1 = V : objet contenant la valeur
 *	  A.internalRep.twoPtrValue.ptr2 = T : objet contenant le type
 *
 *	T est de deux sortes :
 *	  - T RÉSOLU : objet privé, de type "typeref", interné par
 *	    (descripteur, variante). Il épingle le descripteur et la balise
 *	    d'une somme. Sa chaîne est le nom du type.
 *	  - T BRUT : simple objet chaîne, copie privée du texte du type
 *	    (annotation fabriquée par le parseur, résolue à la consommation).
 *
 *	La chaîne de A est celle de V : l'annotation est invisible.
 *	setFromAny échoue toujours : seul le code d'ici fabrique des A.
 *
 *	Écart avec la spécification : T ne cache pas une résolution « par
 *	nom avec époque » mais épingle directement le descripteur, ce qui
 *	donne le même comportement observable (le type survit à une
 *	redéfinition) sans époque.
 */

#include "tclTypes.h"
#include "tclAnnotInt.h"

/* --------------------------------------------------------------------
 * Utilitaires
 * -------------------------------------------------------------------- */

void
TclDiscard(Tcl_Obj *objPtr)
{
    if (objPtr != NULL) {
	Tcl_IncrRefCount(objPtr);
	Tcl_DecrRefCount(objPtr);
    }
}

void
TclVecAdd(TclObjVec *vec, Tcl_Obj *objPtr)
{
    if (vec->n == vec->cap) {
	vec->cap = vec->cap ? 2 * vec->cap : 8;
	vec->v = (Tcl_Obj **) Tcl_Realloc(vec->v, vec->cap * sizeof(Tcl_Obj *));
    }
    Tcl_IncrRefCount(objPtr);
    vec->v[vec->n++] = objPtr;
}

void
TclVecFree(TclObjVec *vec)
{
    Tcl_Size i;

    for (i = 0; i < vec->n; i++) {
	Tcl_DecrRefCount(vec->v[i]);
    }
    if (vec->v != NULL) {
	Tcl_Free(vec->v);
    }
    vec->v = NULL;
    vec->n = vec->cap = 0;
}

/* Table des T internés, une par interpréteur (données associées). */

static void
DeleteRefData(void *clientData, Tcl_Interp *interp)
{
    RefData *rd = (RefData *) clientData;
    Tcl_HashSearch search;
    Tcl_HashEntry *hPtr;

    if (interp != NULL && ((Interp *) interp)->typeRefsData == rd) {
	((Interp *) interp)->typeRefsData = NULL;
    }
    for (hPtr = Tcl_FirstHashEntry(&rd->refs, &search); hPtr != NULL;
	    hPtr = Tcl_NextHashEntry(&search)) {
	Tcl_Obj *t = (Tcl_Obj *) Tcl_GetHashValue(hPtr);
	TclType *tp = TYPEREF_TP(t);
	int k;

	/* v16u : le type peut survivre à cet interpréteur (sa table est
	 * gardée par les valeurs) ; son cache ne doit pas garder un objet
	 * libéré. t garde la table en vie jusqu'à sa libération. */
	for (k = 0; k < 8; k++) {
	    if (tp->refCache[k] == t) {
		tp->refCache[k] = NULL;
	    }
	}
	Tcl_DecrRefCount(t);
    }
    Tcl_DeleteHashTable(&rd->refs);
    Tcl_Free(rd);
}

RefData *
TclAnnotRefData(Tcl_Interp *interp)
{
    RefData *rd = (RefData *) ((Interp *) interp)->typeRefsData;

    if (rd == NULL) {
	rd = (RefData *) Tcl_Alloc(sizeof(RefData));
	Tcl_InitHashTable(&rd->refs, TCL_STRING_KEYS);
	Tcl_SetAssocData(interp, "tclTypeRefs", DeleteRefData, rd);
	((Interp *) interp)->typeRefsData = rd;
    }
    return rd;
}

/* --------------------------------------------------------------------
 * Type d'objet "annotated"
 * -------------------------------------------------------------------- */

static Tcl_FreeInternalRepProc	FreeAnnotated;
static void FreeAnnotatedReps(Tcl_Obj *objPtr);
static Tcl_DupInternalRepProc	DupAnnotated;
static Tcl_UpdateStringProc	UpdateStringOfAnnotated;
static Tcl_SetFromAnyProc	SetAnnotatedFromAny;

#ifdef TCL_OBJTYPE_V2
/*
 * Vue "liste" d'une valeur annotée (Tcl 9, listes abstraites).
 *
 * Le type "annotated" fournit les procédures de liste de Tcl_ObjType V2 :
 * toutes les commandes de liste (lindex, llength, lrange, foreach, in...)
 * passent par elles au lieu de réinterpréter la chaîne.
 *
 *   - contenu de genre list, dict ou produit : la vue est la liste de V ;
 *   - contenu scalaire (string, int, double, énumération, variante inconnue) :
 *     la valeur est UN SEUL élément, "hello world" n'est pas deux mots.
 *
 * lset (setElementProc) et lappend, lreplace, linsert (replaceProc) sont
 * fournies aussi : sans elles le noyau transforme l'objet en liste ordinaire
 * (SetListFromAny) et l'annotation, donc le contrat, est perdue en silence.
 * Ici la liste modifiée est REVALIDÉE contre le type, et l'objet garde son
 * annotation ; en cas d'échec il reste inchangé.
 */
/* Enveloppes transparentes (Tcl_ObjType version 3) : le contenu pour un
 * usage du noyau. */
static Tcl_ObjTypeContentProc AnnotContentProc;
static Tcl_ObjTypeSetContentProc AnnotSetContentProc;

#define ANNOT_LIST_PROCS TCL_OBJTYPE_V3(TclAnnotListLength, TclAnnotListIndex, \
	TclAnnotListSlice, TclAnnotListReverse, TclAnnotListGetElements, \
	TclAnnotListSetElement, TclAnnotListReplace, TclAnnotListIn, \
	AnnotContentProc, AnnotSetContentProc)

/*
 * L'enveloppe d'annotation (6 décembre, temps 2c) : sur une valeur typée et
 * notée, Annot(Typé(V)), les lectures passent à l'enveloppe intérieure, qui
 * a les éléments typés (et ses chemins rapides). Les autres cas, et les
 * écritures, gardent pour l'instant le chemin général.
 */
static Tcl_ObjTypeLengthProc AnnotEnvLength;
static Tcl_ObjTypeIndexProc AnnotEnvIndex;
static Tcl_ObjTypeGetElements AnnotEnvGetElements;
static Tcl_ObjTypeInOperatorProc AnnotEnvIn;
#define ANNOT_ENV_LIST_PROCS TCL_OBJTYPE_V3(AnnotEnvLength, AnnotEnvIndex, \
	TclAnnotListSlice, TclAnnotListReverse, AnnotEnvGetElements, \
	TclAnnotListSetElement, TclAnnotListReplace, AnnotEnvIn, \
	AnnotContentProc, AnnotSetContentProc)
#else
#define ANNOT_LIST_PROCS TCL_OBJTYPE_V0
#define ANNOT_ENV_LIST_PROCS TCL_OBJTYPE_V0
#endif

/*
 * Nos trois enveloppes, dans un seul tableau : TCL_ANNOT_P est un test
 * d'intervalle (une soustraction, une comparaison) au lieu de trois.
 *   [0] "annotated" : Annot(V), l'annotation
 *   [1] "typed"     : Typé(V), le type (même disposition, mêmes procédures)
 *   [2] "word"      : l'enveloppe de MOT (TIP 1 § 3.8, plus bas)
 * Une valeur typée ET annotée est Annot(Typé(V)), l'annotation dehors (ses
 * notes dans l'état {NULL, N}).
 */
static void FreeWord(Tcl_Obj *o);
static void DupWord(Tcl_Obj *src, Tcl_Obj *dup);
static void UpdateStringOfWord(Tcl_Obj *o);

const Tcl_ObjType tclEnvelopeObjTypes[3] = {
    {"annotated", FreeAnnotated, DupAnnotated, UpdateStringOfAnnotated,
	SetAnnotatedFromAny, ANNOT_ENV_LIST_PROCS},
    {"typed", FreeAnnotated, DupAnnotated, UpdateStringOfAnnotated,
	SetAnnotatedFromAny, ANNOT_LIST_PROCS},
    {"word", FreeWord, DupWord, UpdateStringOfWord, NULL,
	ANNOT_LIST_PROCS}	/* transparente : même disposition qu'une
				 * annotation brute, lue par sa vue */
};

const Tcl_ObjType *const TclAnnotatedObjTypePtr = &tclAnnotatedObjType;

const Tcl_ObjType *const TclTypedObjTypePtr = &tclTypedObjType;

/* --------------------------------------------------------------------
 * État {T, N} : le T résolu et les NOTES (nominaux en attente)
 * --------------------------------------------------------------------
 *
 * ptr2 d'une valeur annotée est soit T seul (typeref, ou texte brut du
 * parseur) quand il n'y a pas de note, soit un objet "annotstate" IMMUABLE
 * et partagé {T, N} : T peut être NULL (note seule, « @mm »), N est une
 * liste Tcl de noms, de la plus ancienne à la plus récente.
 */

static int RawIsLocal(Tcl_Interp *interp);
static int LastErrorCodeIs(Tcl_Interp *interp, const char *what);
static Tcl_FreeInternalRepProc	FreeAnnotState;
static Tcl_DupInternalRepProc	DupAnnotState;
static Tcl_UpdateStringProc	UpdateStringOfAnnotState;
static Tcl_SetFromAnyProc	SetAnnotStateFromAny;

const Tcl_ObjType tclAnnotStateObjType = {
    "annotstate", FreeAnnotState, DupAnnotState, UpdateStringOfAnnotState,
    SetAnnotStateFromAny, TCL_OBJTYPE_V0
};

static void
FreeAnnotState(Tcl_Obj *objPtr)
{
    Tcl_Obj *t = ANNOTSTATE_T(objPtr);
    Tcl_Obj *n = ANNOTSTATE_N(objPtr);

    if (t != NULL) {
	Tcl_DecrRefCount(t);
    }
    if (n != NULL) {
	Tcl_DecrRefCount(n);
    }
}

static void
DupAnnotState(Tcl_Obj *srcPtr, Tcl_Obj *dupPtr)
{
    Tcl_ObjInternalRep ir;

    ANNOTSTATE_IR_SET(&ir, ANNOTSTATE_T(srcPtr), ANNOTSTATE_N(srcPtr));
    if (ANNOTSTATE_IR_T(&ir) != NULL) {
	Tcl_IncrRefCount(ANNOTSTATE_IR_T(&ir));
    }
    if (ANNOTSTATE_IR_N(&ir) != NULL) {
	Tcl_IncrRefCount(ANNOTSTATE_IR_N(&ir));
    }
    Tcl_StoreInternalRep(dupPtr, &tclAnnotStateObjType, &ir);
}

/*
 * Les notes, pour la lecture (note get, type get @) : v17h, un ensemble —
 * triées, sans doublon, jointes par « , » (le point dit l'imbrication dans
 * une note, {int@a.b,c}). Les notes telles quelles, sans l'encodage %XX de
 * type canonic.
 */
static int
NoteCmp(const void *a, const void *b)
{
    return strcmp(Tcl_GetString(*(Tcl_Obj *const *) a),
	    Tcl_GetString(*(Tcl_Obj *const *) b));
}

Tcl_Obj *
TclAnnotNotesJoined(Tcl_Obj *notes)
{
    Tcl_Obj **elv, **v;
    Tcl_Size n, i, k = 0;
    Tcl_Obj *res = Tcl_NewObj();

    if (notes == NULL || Tcl_ListObjGetElements(NULL, notes, &n, &elv)
	    != TCL_OK || n == 0) {
	return res;
    }
    v = (Tcl_Obj **) Tcl_Alloc(n * sizeof(Tcl_Obj *));
    for (i = 0; i < n; i++) {
	Tcl_Size el;

	(void) Tcl_GetStringFromObj(elv[i], &el);
	if (el > 0) {
	    v[k++] = elv[i];		/* (v16m : pas la marque d'expiration) */
	}
    }
    qsort(v, k, sizeof(Tcl_Obj *), NoteCmp);
    for (i = 0; i < k; i++) {
	if (i > 0 && strcmp(Tcl_GetString(v[i]), Tcl_GetString(v[i - 1]))
		== 0) {
	    continue;
	}
	if (Tcl_GetCharLength(res) > 0) {
	    Tcl_AppendToObj(res, ",", 1);
	}
	Tcl_AppendObjToObj(res, v[i]);
    }
    Tcl_Free(v);
    return res;
}

static void
UpdateStringOfAnnotState(Tcl_Obj *objPtr)
{
    Tcl_Obj *j = TclAnnotNotesJoined(ANNOTSTATE_N(objPtr));
    Tcl_Size len;
    const char *b;

    Tcl_IncrRefCount(j);
    b = Tcl_GetStringFromObj(j, &len);
    Tcl_InitStringRep(objPtr, "@", 1);
    Tcl_AppendToObj(objPtr, b, len);
    Tcl_DecrRefCount(j);
}

static int
SetAnnotStateFromAny(Tcl_Interp *interp, Tcl_Obj *objPtr)
{
    (void) objPtr;
    if (interp != NULL) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj(
		"annotation states cannot be created from strings", -1));
    }
    return TCL_ERROR;
}

/* TclAnnotIsTypeRef, TclAnnotSplitT : en ligne dans tclAnnotInt.h. */

/* Construit le ptr2 pour (T, N) : T seul sans note ; NULL si rien du tout.
 * Le résultat n'a pas de référence propre (l'appelant l'attache). */
Tcl_Obj *
TclAnnotStateObj(Tcl_Obj *tPtr, Tcl_Obj *nPtr)
{
    Tcl_Size n = 0;
    Tcl_Obj *st;
    Tcl_ObjInternalRep ir;

    if (nPtr != NULL) {
	Tcl_ListObjLength(NULL, nPtr, &n);
    }
    if (n == 0) {
	return tPtr;
    }
    st = Tcl_NewObj();
    if (tPtr != NULL) {
	Tcl_IncrRefCount(tPtr);
    }
    Tcl_IncrRefCount(nPtr);
    ANNOTSTATE_IR_SET(&ir, tPtr, nPtr);
    Tcl_StoreInternalRep(st, &tclAnnotStateObjType, &ir);
    TclInvalidateStringRep(st);
    return st;
}

/* Les notes d'une valeur (liste, non possédée), ou NULL. */
Tcl_Obj *
TclAnnotNotes(Tcl_Obj *objPtr)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(objPtr, ir_);
    Tcl_Obj *t, *n;

    if (ir == NULL) {
	return NULL;
    }
    TclAnnotViewTN(ir, &t, &n);
    return n;
}

/*
 * v17e : le méta-type d'une valeur. Les annotations locales ({/v}, {-x})
 * ne comptent pas ; un texte brut non résolu ({this}6, list {int}5) est une
 * note.
 */
static int
IsNoteText(Tcl_Obj *o)
{
    Tcl_Size len;
    const char *txt = Tcl_GetStringFromObj(o, &len);

    return len > 0 && txt[0] != '-' && !TclLabelIs(txt, len);
}

TclMeta
TclAnnotMeta(Tcl_Obj *objPtr)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(objPtr, ir_);
    Tcl_Obj *t, *n, **nv;
    Tcl_Size nn = 0, k;
    int typed = 0, noted = 0;

    if (ir == NULL) {
	return TCL_META_BARE;
    }
    TclAnnotViewTN(ir, &t, &n);
    if (t != NULL) {
	if (TclAnnotIsTypeRef(t)) {
	    typed = 1;
	} else if (IsNoteText(t)) {
	    noted = 1;			/* texte brut : une note */
	}
    }
    if (!noted && n != NULL
	    && TclListObjGetElements(NULL, n, &nn, &nv) == TCL_OK) {
	for (k = 0; k < nn; k++) {
	    if (IsNoteText(nv[k])) {
		noted = 1;
		break;
	    }
	}
    }
    return typed ? (noted ? TCL_META_TYPED_NOTED : TCL_META_TYPED)
	    : (noted ? TCL_META_NOTED : TCL_META_BARE);
}

/* v17e : objPtr, une note de plus (compte 0), posée expirée (sous une
 * marque, v16m) : une métadonnée, affichée, jamais résolue. */
Tcl_Obj *
TclAnnotAddNote(Tcl_Obj *objPtr, Tcl_Obj *note)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(objPtr, ir_);
    Tcl_Obj *t = NULL, *n = NULL, *nl, *content = objPtr;

    if (ir != NULL) {
	content = Tcl_DuplicateObj(ir->v);
	TclAnnotViewTN(ir, &t, &n);
    }
    nl = (n != NULL) ? Tcl_DuplicateObj(n) : Tcl_NewListObj(0, NULL);
    Tcl_ListObjAppendElement(NULL, nl, note);
    Tcl_ListObjAppendElement(NULL, nl, Tcl_NewObj());	/* la marque */
    return TclAnnotMake(content, TclAnnotStateObj(t, nl));
}

/*
 * v17c : les notes d'une valeur, telles qu'un lecteur les voit (note get),
 * en liste (compte 0), sans les marques d'expiration.
 */
Tcl_Obj *
TclAnnotNoteList(Tcl_Interp *interp, Tcl_Obj *objPtr)
{
    Tcl_Obj *norm = TclAnnotNormalize(interp, objPtr), *notes, *res, **elv;
    Tcl_Size n = 0, i;

    Tcl_IncrRefCount(norm);
    notes = TclAnnotPendingOfEx(norm, 0, 1);
    Tcl_IncrRefCount(notes);
    res = Tcl_NewListObj(0, NULL);
    if (Tcl_ListObjGetElements(NULL, notes, &n, &elv) == TCL_OK) {
	for (i = 0; i < n; i++) {
	    if (Tcl_GetCharLength(elv[i]) > 0) {
		Tcl_ListObjAppendElement(NULL, res, elv[i]);
	    }
	}
    }
    Tcl_DecrRefCount(notes);
    Tcl_DecrRefCount(norm);
    return res;
}

/*
 * v17a : les notes de FROM passent sur TO (un élément qu'un constructeur de
 * liste ou de dict vient de produire depuis FROM). TO, s'il est neuf (compte
 * 0), est consommé. Rend TO tel quel si FROM n'a pas de notes, ou si TO en a
 * déjà.
 */
static Tcl_Size FreshStart(Tcl_Obj *n);
static Tcl_Obj *CarryNotesEx(Tcl_Obj *from, Tcl_Obj *to, int dataOnly);

Tcl_Obj *
TclAnnotCarryNotes(Tcl_Obj *from, Tcl_Obj *to)
{
    return CarryNotesEx(from, to, 0);
}

/*
 * v18k : seulement les notes-données de FROM (expirées, sous la marque) :
 * une annotation encore en attente ({point/x}1, étiquette d'un champ) est
 * pour le constructeur, elle ne suit pas la valeur. Champs d'un produit,
 * écriture par chemin.
 */
Tcl_Obj *
TclAnnotCarryData(Tcl_Obj *from, Tcl_Obj *to)
{
    return CarryNotesEx(from, to, 1);
}

static Tcl_Obj *
CarryNotesEx(Tcl_Obj *from, Tcl_Obj *to, int dataOnly)
{
    Tcl_Obj *n = TclAnnotNotes(from), *t = NULL, *old = NULL, *content = to;
    Tcl_Obj *res;
    TclAnnotView ir_[1], *ir;

    if (n == NULL || to == NULL || to == from) {
	return to;
    }
    /* seules les notes voyagent : pas une étiquette {/v} ni une option
     * {-x}, annotations locales qui expirent avec la commande */
    {
	Tcl_Size nn, k;
	Tcl_Obj **nv, *keep;

	if (TclListObjGetElements(NULL, n, &nn, &nv) != TCL_OK) {
	    return to;
	}
	keep = Tcl_NewListObj(0, NULL);
	if (dataOnly) {
	    nn = FreshStart(n);
	}
	for (k = 0; k < nn; k++) {
	    Tcl_Size len;
	    const char *txt = Tcl_GetStringFromObj(nv[k], &len);

	    if (len == 0 || txt[0] == '-' || TclLabelIs(txt, len)) {
		continue;
	    }
	    Tcl_ListObjAppendElement(NULL, keep, nv[k]);
	}
	Tcl_ListObjLength(NULL, keep, &nn);
	if (nn == 0) {
	    TclDiscard(keep);
	    return to;
	}
	/* v18h : des notes portées par un élément sont des données : elles
	 * restent expirées (sous la marque), jamais en attente pour le
	 * constructeur qui lira l'élément */
	Tcl_ListObjAppendElement(NULL, keep, Tcl_NewObj());
	n = keep;
    }
    ir = TclAnnotGetView(to, ir_);
    if (ir != NULL) {
	content = ir->v;
	TclAnnotViewTN(ir, &t, &old);
	if (old != NULL || (t != NULL && !TclAnnotIsTypeRef(t))) {
	    TclDiscard(n);
	    return to;
	}
    }
    res = TclAnnotMake(ir != NULL ? Tcl_DuplicateObj(content) : to,
	    TclAnnotStateObj(t, n));
    if (ir != NULL && to->refCount == 0) {
	TclDiscard(to);
    }
    return res;
}

/* Valeur A' = A avec le nom ajouté comme note la plus récente. Le type
 * résolu est gardé ; un texte brut non vide (annotation littérale) devient
 * la plus ancienne des notes. */
static Tcl_Obj *
AnnotAddNote(Tcl_Obj *src, Tcl_Obj *nameObj)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(src, ir_);
    Tcl_Obj *content = src, *t = NULL, *n = NULL, *newN, *raw = NULL, *p2;
    Tcl_Obj *res;
    Tcl_Size len;

    if (ir != NULL) {
	content = ir->v;
	TclAnnotViewTN(ir, &t, &n);
	if (t != NULL && !TclAnnotIsTypeRef(t)) {
	    Tcl_GetStringFromObj(t, &len);
	    if (len > 0) {
		raw = t;
		t = NULL;
	    } else {
		/* Marque {} posée hors constructeur : le type ET la pile ont
		 * été effacés ; on annote le contenu nu. */
		t = NULL;
		n = NULL;
	    }
	}
    }
    newN = (n != NULL) ? Tcl_DuplicateObj(n) : Tcl_NewListObj(0, NULL);
    if (raw != NULL) {
	Tcl_ListObjAppendElement(NULL, newN, Tcl_DuplicateObj(raw));
    }
    if (nameObj != NULL) {
	Tcl_ListObjAppendElement(NULL, newN, Tcl_DuplicateObj(nameObj));
    }
    p2 = TclAnnotStateObj(t, newN);
    res = TclAnnotMake(Tcl_DuplicateObj(content), p2);
    return res;
}

/* A' = A avec T remplacé par le type vide {} (les notes restent). */
static Tcl_Obj *
AnnotClearType(Tcl_Obj *src)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(src, ir_);
    Tcl_Obj *content = src, *t, *n = NULL;

    if (ir != NULL) {
	content = ir->v;
	TclAnnotViewTN(ir, &t, &n);
    }
    return TclAnnotMake(Tcl_DuplicateObj(content), TclAnnotStateObj(
	    Tcl_NewStringObj("", 0), n));
}

/* res (fraîche) + les notes d'une autre valeur. */
static Tcl_Obj *
AnnotWithNotes(Tcl_Obj *res, Tcl_Obj *notes)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(res, ir_);
    Tcl_Obj *t, *n;

    if (ir == NULL || notes == NULL) {
	return res;
    }
    TclAnnotViewTN(ir, &t, &n);
    if (n != NULL) {
	return res;
    }
    return TclAnnotMake(Tcl_DuplicateObj(
	    ir->v), TclAnnotStateObj(t, notes));
}

/*
 * Une annotation littérale {mm}5 dont le nom ne se résout pas (ni type, ni
 * caractère local) est une NOTE : on la range dans N. Rend A lui-même si
 * rien ne change, sinon une valeur neuve (sans référence).
 */
Tcl_Obj *
TclAnnotNormalize(Tcl_Interp *interp, Tcl_Obj *objPtr)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(objPtr, ir_);
    Tcl_Obj *t, *n, *saved, *res = objPtr;
    Tcl_Size len;
    const char *text;
    int pending;

    if (ir == NULL || interp == NULL) {
	return objPtr;
    }
    TclAnnotViewTN(ir, &t, &n);
    if (t == NULL || TclAnnotIsTypeRef(t)) {
	return objPtr;
    }
    text = Tcl_GetStringFromObj(t, &len);
    if (len == 0) {
	return objPtr;
    }
    saved = Tcl_GetObjResult(interp);
    Tcl_IncrRefCount(saved);
    pending = (TclTypeParse(interp, text, len) == NULL)
	    && !RawIsLocal(interp);
    Tcl_SetObjResult(interp, saved);
    Tcl_DecrRefCount(saved);
    if (pending) {
	res = AnnotAddNote(objPtr, NULL);
    }
    return res;
}

/*
 * Un scalaire annoté (string, int, un élément atomique...) est une liste
 * d'UN élément, qui est lui-même : foreach f $e rend e, annotation
 * comprise, et l'atomicité se conserve à tous les niveaux d'imbrication.
 * getElementsProc doit rendre un tableau qui vive autant que l'objet : une
 * case (Tcl_Obj *) par objet, dans une table propre au thread, libérée
 * avec l'objet.
 */

typedef struct {
    int init;
    Tcl_HashTable cells;		/* Tcl_Obj* -> Tcl_Obj ** (1 case) */
    Tcl_HashTable words;		/* 13 déc. : Tcl_Obj* -> WordsView *, la
					 * vue en mots d'un appel command/s */
} SelfCells;

typedef struct {
    Tcl_Obj *content;			/* le contenu dont elle vient */
    Tcl_Obj *words;			/* ses mots source */
} WordsView;

static Tcl_ThreadDataKey selfCellsKey;
static int selfCellsEver = 0;	/* une case a-t-elle déjà été créée ? (sinon,
				 * la libération ne cherche rien) */

/* v16s : la table du thread, gardée dans une variable propre au thread
 * (sans Tcl_GetThreadData à chaque libération d'une valeur annotée) ; NULL
 * tant que ce thread n'a créé aucune case. */
#ifdef SELF_TLS
static SELF_TLS SelfCells *selfCellsTls = NULL;
static SELF_TLS int selfCellsExiting = 0;

/* À la fin du thread, avant que ses données ne soient libérées : la
 * libération revient à Tcl_GetThreadData (qui refait une table vide). */
static void
SelfCellsTlsForget(void *cd)
{
    (void) cd;
    selfCellsTls = NULL;
    selfCellsExiting = 1;
}
#endif

static SelfCells *
GetSelfCells(void)
{
    SelfCells *sc = (SelfCells *) Tcl_GetThreadData(&selfCellsKey,
	    sizeof(SelfCells));

    if (!sc->init) {
	Tcl_InitHashTable(&sc->cells, TCL_ONE_WORD_KEYS);
	Tcl_InitHashTable(&sc->words, TCL_ONE_WORD_KEYS);
	sc->init = 1;
    }
#ifdef SELF_TLS
    if (selfCellsTls != sc && !selfCellsExiting) {
	selfCellsTls = sc;
	Tcl_CreateThreadExitHandler(SelfCellsTlsForget, NULL);
    }
#endif
    return sc;
}

Tcl_Obj **
TclAnnotSelfCell(Tcl_Obj *aPtr)
{
    SelfCells *sc = GetSelfCells();
    int isNew;
    Tcl_HashEntry *hPtr = Tcl_CreateHashEntry(&sc->cells, aPtr, &isNew);
    Tcl_Obj **cell;

    if (isNew) {
	selfCellsEver = 1;
	cell = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *));
	*cell = aPtr;			/* pas de référence : aPtr survit */
	Tcl_SetHashValue(hPtr, cell);
    }
    return (Tcl_Obj **) Tcl_GetHashValue(hPtr);
}

/*
 * v18k : le détecteur de pertes. Une valeur annotée dont la représentation
 * est remplacée (une conversion, pas une libération : length != -1, voir
 * TclFreeObj) perd son type et ses notes ; la chaîne reste. Allumé par
 * TCL_TYPE_TRACE=lost (rapport sur stderr) ou ::tcl::unsupported::annotlost
 * on (relevé lu par annotlost get). Chaque perte : la commande en cours (le
 * cadre de l'interpréteur), le type, les notes, la valeur.
 */
typedef struct LostData {
    int on;			/* relevé allumé dans ce thread */
    int toStderr;		/* TCL_TYPE_TRACE=lost */
    int busy;			/* (pas de récursion) */
    Tcl_Interp *interp;		/* pour la commande en cours */
    Tcl_Obj *list;		/* les pertes relevées */
} LostData;
static Tcl_ThreadDataKey lostKey;
static int lostEver = -1;	/* -1 : l'environnement pas encore lu */

static LostData *
LostThread(void)
{
    return (LostData *) Tcl_GetThreadData(&lostKey, sizeof(LostData));
}

static int
LostEnvOn(void)
{
    const char *e = getenv("TCL_TYPE_TRACE");

    return e != NULL && strstr(e, "lost") != NULL;
}

/* La commande en cours de interp (sa première ligne, 80 caractères). */
static Tcl_Obj *
LostCurrentCmd(Tcl_Interp *interp)
{
    Interp *iPtr = (Interp *) interp;
    CmdFrame *f, copy;
    const char *c, *e;
    Tcl_Size len;

    if (interp == NULL || (f = iPtr->cmdFramePtr) == NULL) {
	return Tcl_NewObj();
    }
    if (f->type == TCL_LOCATION_PREBC) {
	return Tcl_NewObj();		/* précompilé : rien à dire */
    }
    if (f->type == TCL_LOCATION_BC) {
	/* comme info frame : sur une copie (le cadre garde son type) ; la
	 * référence au chemin que pose TclGetSrcInfoForPc est rendue */
	copy = *f;
	f = &copy;
	TclGetSrcInfoForPc(f);
	if (f->type == TCL_LOCATION_SOURCE && f->data.eval.path != NULL) {
	    Tcl_DecrRefCount(f->data.eval.path);
	}
    }
    if (f->cmd == NULL) {
	return Tcl_NewObj();
    }
    c = f->cmd;
    len = f->len;
    e = (const char *) memchr(c, '\n', len);
    if (e != NULL) {
	len = e - c;
    }
    if (len > 80) {
	len = 80;
    }
    return Tcl_NewStringObj(c, len);
}

static void
LostRecord(Tcl_Obj *objPtr)
{
    LostData *ld = LostThread();
    Tcl_Obj *t0 = NULL, *n0 = NULL, *content, *rec, *typeName = NULL;
    Tcl_Size nn = 0, i;
    Tcl_Obj **nv;
    int notes = 0;
    TclAnnotView lv_[1];

    if (ld->on == 0 && lostEver == 1 && LostEnvOn()) {
	ld->on = ld->toStderr = 1;
    }
    if (!ld->on || ld->busy) {
	return;
    }
    TclAnnotViewTN(TclAnnotGetView(objPtr, lv_), &t0, &n0);
    if (n0 != NULL && Tcl_ListObjGetElements(NULL, n0, &nn, &nv) == TCL_OK) {
	for (i = 0; i < nn; i++) {
	    if (Tcl_GetCharLength(nv[i]) > 0) {
		notes++;
	    }
	}
    }
    if (!TclAnnotIsTypeRef(t0) && notes == 0) {
	return;				/* rien à perdre */
    }
    ld->busy = 1;
    if (TclAnnotIsTypeRef(t0)) {
	TclType *tp = TYPEREF_TP(t0);

	typeName = Tcl_NewStringObj(tp->name, TCL_AUTO_LENGTH);
    } else {
	typeName = Tcl_NewObj();
    }
    content = lv_->v;
    rec = Tcl_NewListObj(0, NULL);
    Tcl_ListObjAppendElement(NULL, rec, Tcl_NewStringObj("cmd", 3));
    Tcl_ListObjAppendElement(NULL, rec, LostCurrentCmd(ld->interp));
    Tcl_ListObjAppendElement(NULL, rec, Tcl_NewStringObj("type", 4));
    Tcl_ListObjAppendElement(NULL, rec, typeName);
    Tcl_ListObjAppendElement(NULL, rec, Tcl_NewStringObj("notes", 5));
    Tcl_ListObjAppendElement(NULL, rec, Tcl_NewWideIntObj(notes));
    Tcl_ListObjAppendElement(NULL, rec, Tcl_NewStringObj("value", 5));
    Tcl_ListObjAppendElement(NULL, rec, Tcl_NewStringObj(
	    Tcl_GetString(content), content->length > 60 ? 60
	    : content->length));
    if (ld->toStderr) {
	fprintf(stderr, "[annotation perdue] %s\n", Tcl_GetString(rec));
    }
    if (ld->list == NULL) {
	ld->list = Tcl_NewListObj(0, NULL);
	Tcl_IncrRefCount(ld->list);
    }
    if (Tcl_IsShared(ld->list)) {
	Tcl_Obj *c = Tcl_DuplicateObj(ld->list);

	Tcl_DecrRefCount(ld->list);
	ld->list = c;
	Tcl_IncrRefCount(c);
    }
    Tcl_ListObjAppendElement(NULL, ld->list, rec);
    ld->busy = 0;
}

/* ::tcl::unsupported::annotlost on|off|get|clear */
int
TclAnnotLostObjCmd(void *cd, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    static const char *const subs[] = {"clear", "get", "off", "on", NULL};
    LostData *ld = LostThread();
    int idx;

    (void) cd;
    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "on|off|get|clear");
	return TCL_ERROR;
    }
    if (Tcl_GetIndexFromObj(interp, objv[1], subs, "subcommand", 0, &idx)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    switch (idx) {
    case 3:				/* on */
	ld->on = 1;
	ld->interp = interp;
	lostEver = 1;
	break;
    case 2:				/* off */
	ld->on = 0;
	break;
    case 1:				/* get : et vider */
	Tcl_SetObjResult(interp, ld->list != NULL ? ld->list : Tcl_NewObj());
	/* FALLTHRU */
    case 0:				/* clear */
	if (ld->list != NULL) {
	    Tcl_DecrRefCount(ld->list);
	    ld->list = NULL;
	}
	break;
    }
    return TCL_OK;
}

/* Au chargement : TCL_TYPE_TRACE=lost allume le relevé de cet interp. */
void
TclAnnotLostInit(Tcl_Interp *interp)
{
    if (lostEver == -1) {
	lostEver = LostEnvOn() ? 1 : 0;
    }
    if (lostEver == 1 && LostEnvOn()) {
	LostData *ld = LostThread();

	ld->on = ld->toStderr = 1;
	if (ld->interp == NULL) {
	    ld->interp = interp;
	}
    }
}

static void
FreeAnnotated(Tcl_Obj *objPtr)
{
    SelfCells *sc;

    if (lostEver == 1 && objPtr->length != TCL_INDEX_NONE) {
	LostRecord(objPtr);		/* v18k : une conversion, pas une fin */
    }

    if (!selfCellsEver) {
	FreeAnnotatedReps(objPtr);
	return;
    }
#ifdef SELF_TLS
    sc = selfCellsTls;			/* NULL : aucune case dans ce thread
					 * (ou fin du thread) */
    if (sc == NULL) {
	sc = selfCellsExiting ? (SelfCells *) Tcl_GetThreadData(&selfCellsKey,
		sizeof(SelfCells)) : GetSelfCells();
    }
    if (sc->init && sc->cells.numEntries > 0) {
#else
    sc = (SelfCells *) Tcl_GetThreadData(&selfCellsKey, sizeof(SelfCells));
    if (sc->init && sc->cells.numEntries > 0) {
#endif
	Tcl_HashEntry *hPtr = Tcl_FindHashEntry(&sc->cells, objPtr);

	if (hPtr != NULL) {
	    Tcl_Free(Tcl_GetHashValue(hPtr));
	    Tcl_DeleteHashEntry(hPtr);
	}
    }
    if (sc->init && sc->words.numEntries > 0) {
	Tcl_HashEntry *hPtr = Tcl_FindHashEntry(&sc->words, objPtr);

	if (hPtr != NULL) {
	    WordsView *wv = (WordsView *) Tcl_GetHashValue(hPtr);

	    Tcl_DecrRefCount(wv->content);
	    Tcl_DecrRefCount(wv->words);
	    Tcl_Free(wv);
	    Tcl_DeleteHashEntry(hPtr);
	}
    }
    FreeAnnotatedReps(objPtr);
}

/*
 * 13 décembre : la vue en mots d'un appel command/s (une commande en texte) :
 * ses mots source, gardés avec l'objet (une vue liste doit vivre autant que
 * lui), refaite si le contenu a changé. NULL si le texte n'est pas une
 * commande seule.
 */
Tcl_Obj *
TclAnnotWordsView(Tcl_Obj *aPtr, Tcl_Obj *content)
{
    SelfCells *sc = GetSelfCells();
    int isNew;
    Tcl_HashEntry *hPtr = Tcl_CreateHashEntry(&sc->words, aPtr, &isNew);
    WordsView *wv;
    Tcl_Obj *w;
    Tcl_Size len;
    const char *s;

    selfCellsEver = 1;
    if (!isNew) {
	wv = (WordsView *) Tcl_GetHashValue(hPtr);
	if (wv->content == content) {
	    return wv->words;
	}
	Tcl_DecrRefCount(wv->content);
	Tcl_DecrRefCount(wv->words);
	Tcl_Free(wv);
	Tcl_DeleteHashEntry(hPtr);
	hPtr = Tcl_CreateHashEntry(&sc->words, aPtr, &isNew);
    }
    s = Tcl_GetStringFromObj(content, &len);
    w = TclWordsOfText(NULL, s, len);
    if (w == NULL) {
	Tcl_DeleteHashEntry(hPtr);
	return NULL;
    }
    wv = (WordsView *) Tcl_Alloc(sizeof(WordsView));
    wv->content = content;
    Tcl_IncrRefCount(content);
    wv->words = w;
    Tcl_IncrRefCount(w);
    Tcl_SetHashValue(hPtr, wv);
    return w;
}

static void
FreeAnnotatedReps(Tcl_Obj *objPtr)
{
    Tcl_DecrRefCount(TCL_ANNOT_SLOT(objPtr));
    Tcl_DecrRefCount(TCL_ANNOT_S(objPtr));
}

/* --------------------------------------------------------------------
 * 14 décembre : le nœud Source(V, src). Une valeur typée évaluable (un
 * script, une expression, une commande en texte) garde à côté de son
 * contenu V le texte source qu'elle évalue : l'objet passé par l'appelant
 * (le littéral, qui porte son bytecode et que la TIP 280 retrouve par son
 * adresse), ou un texte recomposé une fois. Le nœud n'est valide que tant
 * que la valeur a sa chaîne : toute écriture de V l'efface, et une chaîne
 * refaite ensuite repart de V (le nœud est alors retiré).
 * -------------------------------------------------------------------- */

static void
FreeSourced(Tcl_Obj *o)
{
    Tcl_DecrRefCount((Tcl_Obj *) o->internalRep.twoPtrValue.ptr1);
    Tcl_DecrRefCount((Tcl_Obj *) o->internalRep.twoPtrValue.ptr2);
}

static void
DupSourced(Tcl_Obj *src, Tcl_Obj *dup)
{
    Tcl_ObjInternalRep ir;
    Tcl_Obj *v = Tcl_DuplicateObj((Tcl_Obj *) src->internalRep.twoPtrValue.ptr1);
    Tcl_Obj *s = (Tcl_Obj *) src->internalRep.twoPtrValue.ptr2;

    Tcl_IncrRefCount(v);
    Tcl_IncrRefCount(s);
    ir.twoPtrValue.ptr1 = v;
    ir.twoPtrValue.ptr2 = s;
    Tcl_StoreInternalRep(dup, src->typePtr, &ir);
}

static void
UpdateStringOfSourced(Tcl_Obj *o)
{
    Tcl_Size len;
    const char *b = Tcl_GetStringFromObj(
	    (Tcl_Obj *) o->internalRep.twoPtrValue.ptr1, &len);

    Tcl_InitStringRep(o, b, len);
}

/* deux types, pour que le nœud dise comment s'évalue sa source : un
 * script (0) ou une expression (1) ; le relais n'a rien d'autre à lire */
const Tcl_ObjType tclSourcedObjTypes[2] = {{
    "sourced", FreeSourced, DupSourced, UpdateStringOfSourced, NULL,
    TCL_OBJTYPE_V0
}, {
    "sourcedExpr", FreeSourced, DupSourced, UpdateStringOfSourced, NULL,
    TCL_OBJTYPE_V0
}};

/* Retirer le nœud : la case reprend V. */
static void
SourceStrip(Tcl_Obj *a)
{
    Tcl_Obj *node = TCL_ANNOT_SLOT(a), *v;

    if (node == NULL || !TclIsSourcedNode(node)) {
	return;
    }
    v = (Tcl_Obj *) node->internalRep.twoPtrValue.ptr1;
    Tcl_IncrRefCount(v);
    TCL_ANNOT_IR_SETV(&a->internalRep, v);
    Tcl_DecrRefCount(node);
}

/* Poser le nœud (V, src) ; la case passe sa référence à V au nœud. */
static void
SourceInstall(Tcl_Obj *a, Tcl_Obj *src, int isExpr)
{
    Tcl_Obj *node, *v;
    Tcl_ObjInternalRep ir;

    SourceStrip(a);
    v = TCL_ANNOT_SLOT(a);
    TclNewObj(node);
    TclInvalidateStringRep(node);
    Tcl_IncrRefCount(src);
    ir.twoPtrValue.ptr1 = v;		/* la référence de la case */
    ir.twoPtrValue.ptr2 = src;
    Tcl_StoreInternalRep(node, &tclSourcedObjTypes[isExpr != 0], &ir);
    Tcl_IncrRefCount(node);
    TCL_ANNOT_IR_SETV(&a->internalRep, node);
}

/* Le texte source, posé au besoin (la chaîne de la valeur, une fois).
 * Emprunté. */
Tcl_Obj *
TclTypedSourceOf(Tcl_Obj *a, int isExpr)
{
    Tcl_Obj *src = TclTypedPeekSource(a);
    Tcl_Size len;
    const char *b;

    if (src != NULL || a->typePtr != &tclTypedObjType) {
	return src;
    }
    SourceStrip(a);			/* périmé : V a changé */
    b = Tcl_GetStringFromObj(a, &len);
    src = Tcl_NewStringObj(b, len);
    SourceInstall(a, src, isExpr);
    return src;
}

/*
 * Une valeur typée évaluable faite d'un texte : ce texte (l'objet même) en
 * est la source, et sa chaîne. arg est le mot de l'appelant.
 */
void
TclTypedSetSource(Tcl_Obj *a, Tcl_Obj *arg)
{
    TclType *tp = NULL;
    const TclType *root;
    Tcl_Size len;
    const char *b;

    if (a == arg || a->typePtr != &tclTypedObjType || TclIsAnnotated(arg)
	    || TclAnnotInfo(a, NULL, &tp, NULL, NULL) != 1 || tp == NULL) {
	return;
    }
    root = TclTypeSumRoot(tp);
    if (tp->reserved != TCLT_RESERVED_SCRIPT && (root == NULL
	    || root->reserved != TCLT_RESERVED_EXPR)) {
	return;
    }
    SourceInstall(a, arg, tp->reserved != TCLT_RESERVED_SCRIPT);
    b = Tcl_GetStringFromObj(arg, &len);
    TclInvalidateStringRep(a);
    Tcl_InitStringRep(a, b, len);
}

/*
 * V est dupliqué : Tcl_IsShared(V) ignore le partage de A, donc deux A
 * ne doivent jamais partager le même V (voir spécification §6). T est
 * partagé, car privé et immuable.
 */
static void
DupAnnotated(Tcl_Obj *srcPtr, Tcl_Obj *dupPtr)
{
    Tcl_ObjInternalRep ir;
    Tcl_Obj *vPtr, *tPtr = TCL_ANNOT_S(srcPtr);

    /* 14 décembre : un nœud Source se recopie avec V, sa source partagée
     * (la copie reçoit aussi la chaîne, qui le garde valide) */
    vPtr = Tcl_DuplicateObj(TCL_ANNOT_SLOT(srcPtr));

    Tcl_IncrRefCount(vPtr);
    Tcl_IncrRefCount(tPtr);
    TCL_ANNOT_IR_SET(&ir, vPtr, tPtr);
    Tcl_StoreInternalRep(dupPtr, srcPtr->typePtr, &ir);	/* annotée ou typée */
}

/* L'annotation est une MÉTA-DONNÉE : chaîne de A = chaîne de V. */
static void
UpdateStringOfAnnotated(Tcl_Obj *objPtr)
{
    Tcl_Obj *vPtr;
    Tcl_Size len;
    const char *bytes;

    /* 14 décembre : une chaîne refaite vient de V ; un nœud Source n'est
     * plus à jour (V a changé depuis) */
    SourceStrip(objPtr);
    vPtr = TCL_ANNOT_V(objPtr);

    if (objPtr->typePtr == &tclTypedObjType && (TclTypedIsScript(objPtr)
	    || TclTypedIsCommand(objPtr))) {
	/* 7 décembre : un script structuré s'écrit en texte de script ;
	 * 13 décembre : une commande /l avec les têtes de ses mots */
	Tcl_Obj *txt = TclTypedIsScript(objPtr) ? TclTypedScriptText(objPtr)
		: TclTypedCommandText(objPtr);

	if (txt != NULL) {
	    Tcl_IncrRefCount(txt);
	    bytes = Tcl_GetStringFromObj(txt, &len);
	    Tcl_InitStringRep(objPtr, bytes, len);
	    Tcl_DecrRefCount(txt);
	    return;
	}
    }
    if (objPtr->typePtr == &tclTypedObjType) {
	/* 13 décembre : une liste d'expressions, chacune en texte source */
	TclType *lt = NULL;
	Tcl_Obj **ev;
	Tcl_Size en, k;

	if (TclAnnotInfo(objPtr, NULL, &lt, NULL, NULL) == 1 && lt != NULL
		&& lt->kind == TCLT_LIST && TclTypeIsExpr(lt->elem)
		&& Tcl_ListObjGetElements(NULL, vPtr, &en, &ev) == TCL_OK) {
	    Tcl_Obj *l = Tcl_NewListObj(0, NULL);

	    Tcl_IncrRefCount(l);
	    for (k = 0; k < en; k++) {
		Tcl_ListObjAppendElement(NULL, l, TclExprTreeText(ev[k]));
	    }
	    bytes = Tcl_GetStringFromObj(l, &len);
	    Tcl_InitStringRep(objPtr, bytes, len);
	    Tcl_DecrRefCount(l);
	    return;
	}
    }
    if (objPtr->typePtr == &tclTypedObjType && TclIsWordsValue(objPtr)
	    && !TclTypedIsCommand(objPtr)) {
	/* 13 décembre : des mots source s'écrivent en commande */
	Tcl_Obj *txt = TclWordsText(vPtr);

	Tcl_IncrRefCount(txt);
	bytes = Tcl_GetStringFromObj(txt, &len);
	Tcl_InitStringRep(objPtr, bytes, len);
	Tcl_DecrRefCount(txt);
	return;
    }
    if (objPtr->typePtr == &tclTypedObjType && TclTypedIsExpr(objPtr)) {
	/* 13 décembre : une expression en arbre s'écrit en texte source */
	Tcl_Obj *txt = TclExprTreeText(vPtr);

	Tcl_IncrRefCount(txt);
	bytes = Tcl_GetStringFromObj(txt, &len);
	Tcl_InitStringRep(objPtr, bytes, len);
	Tcl_DecrRefCount(txt);
	return;
    }
    bytes = Tcl_GetStringFromObj(vPtr, &len);
    Tcl_InitStringRep(objPtr, bytes, len);
}

/* Une chaîne ne devient jamais une annotation par shimmering. */
static int
SetAnnotatedFromAny(Tcl_Interp *interp, Tcl_Obj *objPtr)
{
    (void) objPtr;
    if (interp != NULL) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj(
		"annotated values can only be created by the parser or by "
		"typed assignments", TCL_AUTO_LENGTH));
	Tcl_SetErrorCode(interp, "TCL", "VALUE", "ANNOTATED", (char *) NULL);
    }
    return TCL_ERROR;
}

Tcl_Obj *
TclAnnotMake(Tcl_Obj *vPtr, Tcl_Obj *tPtr)
{
    Tcl_Obj *aPtr, *t, *n, *keepNotes = NULL;
    Tcl_ObjInternalRep ir;

    /*
     * tPtr est T seul (texte brut ou typeref) ou un état {T, N}. Un T résolu
     * fait une enveloppe de type, Typé(V) ; ses notes, s'il y en a, une
     * enveloppe d'annotation autour : Annot(Typé(V)), état {NULL, N}. (Les
     * notes sont des données, ou des options de mot en attente : elles
     * portent sur la valeur entière.)
     */
    Tcl_IncrRefCount(tPtr);
    TclAnnotSplitT(tPtr, &t, &n);
    if (!TclAnnotIsTypeRef(t)) {
	aPtr = Tcl_NewObj();
	Tcl_IncrRefCount(vPtr);
	TCL_ANNOT_IR_SET(&ir, vPtr, tPtr);	/* la référence prise plus haut */
	Tcl_StoreInternalRep(aPtr, &tclAnnotatedObjType, &ir);
	TclInvalidateStringRep(aPtr);
	return aPtr;
    }
    if (n != NULL) {
	keepNotes = n;
	Tcl_IncrRefCount(keepNotes);
    }

    /* v17a : un contenu qui ne porte que des notes (une valeur notée, sans
     * type) devient une valeur typée ET notée : on prend son contenu, et ses
     * notes passent dans l'état de la nouvelle valeur. */
    if (keepNotes == NULL && vPtr->typePtr == &tclAnnotatedObjType) {
	Tcl_Obj *t0, *n0;

	TclAnnotSplitT(TCL_ANNOT_S(vPtr), &t0, &n0);
	if (t0 == NULL && n0 != NULL) {
	    Tcl_Obj *inner = TCL_ANNOT_V(vPtr);

	    keepNotes = n0;
	    Tcl_IncrRefCount(keepNotes);
	    Tcl_IncrRefCount(inner);
	    if (vPtr->refCount == 0) {
		TclDiscard(vPtr);
	    }
	    vPtr = Tcl_DuplicateObj(inner);
	    Tcl_DecrRefCount(inner);
	}
    }

    /* v17a : les nombres prennent leur écriture canonique. Un contenu sans
     * propriétaire (compte 0 : copie ou neuf) est remplacé ; un contenu
     * partagé reste intact, la valeur typée en reçoit un autre. */
    if (vPtr->typePtr != &tclCompactListType
	    && vPtr->typePtr != &tclCompactViewType	/* (24/11 : cases) */
	    && vPtr->typePtr != &tclObjViewType) {	/* (24/11 : vue d'objets) */
	Tcl_Obj *nc = TclTypeNormContent(TYPEREF_TP(t), TYPEREF_VARIANT(t),
		vPtr);

	if (nc != NULL) {
	    if (vPtr->refCount == 0) {
		TclDiscard(vPtr);
	    }
	    vPtr = nc;
	}
    }

    aPtr = Tcl_NewObj();
    Tcl_IncrRefCount(vPtr);
    Tcl_IncrRefCount(t);
    TCL_ANNOT_IR_SET(&ir, vPtr, t);
    Tcl_StoreInternalRep(aPtr, &tclTypedObjType, &ir);
    TclInvalidateStringRep(aPtr);
    Tcl_DecrRefCount(tPtr);
    if (keepNotes != NULL) {
	Tcl_Obj *st, *outer;
	Tcl_Size kn = 0;

	Tcl_ListObjLength(NULL, keepNotes, &kn);
	if (kn == 0) {
	    Tcl_DecrRefCount(keepNotes);
	    return aPtr;			/* (liste de notes vide) */
	}
	st = TclAnnotStateObj(NULL, keepNotes);	/* (la tient) */
	Tcl_DecrRefCount(keepNotes);
	outer = Tcl_NewObj();
	Tcl_IncrRefCount(aPtr);
	Tcl_IncrRefCount(st);
	TCL_ANNOT_IR_SET(&ir, aPtr, st);
	Tcl_StoreInternalRep(outer, &tclAnnotatedObjType, &ir);
	TclInvalidateStringRep(outer);
	return outer;
    }
    return aPtr;
}

/*
 * Le contenu d'une valeur annotée : un niveau LOGIQUE (celui de la vue). Une
 * valeur typée et notée, Annot(Typé(V)), rend V ; une annotation posée sur
 * une valeur typée (étiquettes en attente) rend la valeur typée.
 */
Tcl_Obj *
TclAnnotContent(Tcl_Obj *o)
{
    TclAnnotView v_[1], *v = TclAnnotGetView(o, v_);

    return (v != NULL) ? v->v : o;
}

/*
 * Le contenu, pour un usage du noyau (contentProc, Tcl_ObjType version 3) :
 * un niveau logique (celui de la vue) ; pour porter une représentation
 * interne, l'objet que TclCompactConv désigne ; pour une conversion, les
 * règles strictes des types (TclAnnotUnwrap : un int typé ne se lit pas
 * comme booléen, etc.).
 */
static int
AnnotContentProc(Tcl_Interp *interp, Tcl_Obj *o, int want, Tcl_Obj **cPtr)
{
    if ((want == TCL_CONTENT_CACHE || want == TCL_CONTENT_STRING)
	    && o->typePtr == &tclTypedObjType && (TclTypedIsExpr(o)
	    || TclTypedIsCommand(o) || TclTypedIsScript(o)
	    || TclIsWordsValue(o))) {
	/* 13 décembre : une expression, un appel, un script se lisent en
	 * texte par leur chaîne (têtes des mots comprises), pas par leur
	 * contenu : string range, string first voient ce qu'affiche puts.
	 * 14 décembre : par la source gardée (le nœud), sans anneau */
	*cPtr = TclTypedSourceOf(o, TclTypedIsExpr(o) || (TclTypedIsCommand(o)
		&& TclTypedCommandKind(o) == 'e'));
	return TCL_OK;
    }
    switch (want) {
    case TCL_CONTENT_ANY:
	*cPtr = TclAnnotContent(o);
	return TCL_OK;
    case TCL_CONTENT_CACHE:
	*cPtr = TclCompactConv(TclAnnotContent(o));
	return TCL_OK;
    default:
	return TclAnnotUnwrap(interp, o, want, cPtr);
    }
}

#ifdef TCL_OBJTYPE_V2
static Tcl_Obj *AnnotTypedInner(Tcl_Obj *a);

/*
 * Remplacer le contenu (setContentProc, Tcl_ObjType version 3), en gardant
 * l'enveloppe ; l'objet n'est pas partagé.
 *   - Typé(V) : le nouveau contenu est validé contre le type (une somme
 *     garde sa variante si elle convient), puis mis dans la forme du type
 *     (cases) ; refus sinon, l'objet reste intact ;
 *   - Annot(Typé(V)) : l'écriture passe à l'enveloppe intérieure (copiée si
 *     elle est partagée), les notes restent ;
 *   - Annot(V) : le contenu est remplacé, l'annotation reste (elle n'est pas
 *     un contrat).
 * Une valeur annotée ne peut pas être le contenu (l'annotation est dehors).
 */
static int
AnnotSetContentProc(Tcl_Interp *interp, Tcl_Obj *o, Tcl_Obj *content)
{
    Tcl_Obj *inner;

    if (Tcl_IsShared(o)) {
	Tcl_Panic("%s called with shared object", "AnnotSetContentProc");
    }
    if (content->typePtr == &tclAnnotatedObjType) {
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "the content of an envelope cannot be annotated", -1));
	    Tcl_SetErrorCode(interp, "TCL", "VALUE", "ENVELOPE", (char *) NULL);
	}
	return TCL_ERROR;
    }
    if (o->typePtr == &tclTypedObjType) {
	Tcl_Obj *ref = TCL_ANNOT_S(o), *n;
	TclType *tp;
	int cur, variant = -1;

	if (!TclAnnotIsTypeRef(ref)) {
	    return TclAnnotSwapContent(o, content) ? TCL_OK : TCL_ERROR;
	}
	tp = TYPEREF_TP(ref);
	cur = TYPEREF_VARIANT(ref);
	Tcl_IncrRefCount(content);
	if (TclTypeValidate(interp, tp, content, cur >= 0 ? -2 - cur : -1,
		&variant) != TCL_OK) {
	    Tcl_DecrRefCount(content);
	    return TCL_ERROR;
	}
	n = TclNewAnnotated(interp, tp, variant, content);
	Tcl_DecrRefCount(content);
	Tcl_IncrRefCount(n);
	TclSetDuplicateObj(o, n);	/* même objet, nouvelle valeur typée */
	Tcl_DecrRefCount(n);
	return TCL_OK;
    }
    inner = AnnotTypedInner(o);
    if (inner != NULL) {
	int rc;

	if (Tcl_IsShared(inner)) {
	    Tcl_Obj *copy = Tcl_DuplicateObj(inner);

	    Tcl_IncrRefCount(copy);
	    rc = AnnotSetContentProc(interp, copy, content);
	    if (rc == TCL_OK) {	/* o seul la tient : l'intérieure remplacée */
		Tcl_IncrRefCount(copy);
		TCL_ANNOT_IR_SETV(&o->internalRep, copy);
		Tcl_DecrRefCount(inner);
	    }
	    Tcl_DecrRefCount(copy);
	} else {
	    rc = AnnotSetContentProc(interp, inner, content);
	}
	if (rc == TCL_OK) {
	    TclInvalidateStringRep(o);
	}
	return rc;
    }
    return TclAnnotSwapContent(o, content) ? TCL_OK : TCL_ERROR;
}

/* L'enveloppe typée sous une annotation qui ne porte que des notes (ou
 * NULL) : la forme Annot(Typé(V)) que la vue fusionne. */
static Tcl_Obj *
AnnotTypedInner(Tcl_Obj *a)
{
    Tcl_Obj *inner = TCL_ANNOT_V(a), *t, *n;

    if (inner->typePtr != &tclTypedObjType) {
	return NULL;
    }
    TclAnnotSplitT(TCL_ANNOT_S(a), &t, &n);
    return (t == NULL || TclAnnotIsTypeRef(t)) ? inner : NULL;
}

static Tcl_Size
AnnotEnvLength(Tcl_Obj *a)
{
    Tcl_Obj *inner = AnnotTypedInner(a);

    return TclAnnotListLength(inner != NULL ? inner : a);
}

static int
AnnotEnvIndex(Tcl_Interp *interp, Tcl_Obj *a, Tcl_Size index,
	Tcl_Obj **elemPtr)
{
    Tcl_Obj *inner = AnnotTypedInner(a);

    return TclAnnotListIndex(interp, inner != NULL ? inner : a, index,
	    elemPtr);
}

static int
AnnotEnvGetElements(Tcl_Interp *interp, Tcl_Obj *a, Tcl_Size *objcPtr,
	Tcl_Obj ***objvPtr)
{
    Tcl_Obj *inner = AnnotTypedInner(a);

    return TclAnnotListGetElements(interp, inner != NULL ? inner : a,
	    objcPtr, objvPtr);
}

static int
AnnotEnvIn(Tcl_Interp *interp, Tcl_Obj *valuePtr, Tcl_Obj *a, int *resPtr)
{
    Tcl_Obj *inner = AnnotTypedInner(a);

    return TclAnnotListIn(interp, valuePtr, inner != NULL ? inner : a,
	    resPtr);
}
#endif /* TCL_OBJTYPE_V2 */

/* Les notes d'une section (texte déjà vérifié), en liste de feuilles
 * expirées suivie de la marque : des données, jamais lues comme des types.
 * NULL si le texte ne se lit pas. */
static Tcl_Obj *
SectionNotesList(Tcl_Obj *notes)
{
    Tcl_Obj *leaves, **lv, *n;
    Tcl_Size k, i;

    leaves = TclAnnotNotesParse(NULL, notes);
    if (leaves == NULL) {
	return NULL;
    }
    Tcl_IncrRefCount(leaves);
    n = Tcl_NewListObj(0, NULL);
    Tcl_ListObjGetElements(NULL, leaves, &k, &lv);
    for (i = 0; i < k; i++) {
	Tcl_ListObjAppendElement(NULL, n, TclAnnotNoteLeafText(lv[i]));
    }
    Tcl_DecrRefCount(leaves);
    if (k > 0) {
	Tcl_ListObjAppendElement(NULL, n, Tcl_NewObj());	/* la marque */
    }
    return n;
}

/* Annotation du parseur : T brut = copie privée du texte du type. Avec des
 * sections (6 décembre, {T{ }notes}) : T brut = la tête, les notes sont
 * des données. */
Tcl_Obj *
TclNewRawAnnotation(Tcl_Obj *typeText, Tcl_Obj *content)
{
    Tcl_Size len, hs, hl;
    const char *text = Tcl_GetStringFromObj(typeText, &len);
    Tcl_Obj *notes = NULL, *nl = NULL;

    if (TclAnnotSections(NULL, text, len, &hs, &hl, &notes) == 1) {
	if (notes != NULL) {
	    Tcl_IncrRefCount(notes);
	    nl = SectionNotesList(notes);
	    Tcl_DecrRefCount(notes);
	    if (nl == NULL) {
		goto whole;		/* (vérifié avant : ne devrait pas) */
	    }
	}
	if (hl == 0 && (nl == NULL || TclListObjLength(NULL, nl, &len) != TCL_OK
		|| len == 0)) {
	    if (nl != NULL) {
		TclDiscard(nl);
	    }
	    return Tcl_DuplicateObj(content);	/* {()}x : rien */
	}
	if (hl > 0 && (nl == NULL || TclListObjLength(NULL, nl, &len) != TCL_OK
		|| len == 0)) {
	    /* {{X}()}5 : la marque seule dit que X est écrit en type
	     * explicite (RawExplicit) */
	    if (nl != NULL) {
		TclDiscard(nl);
	    }
	    nl = Tcl_NewListObj(0, NULL);
	    Tcl_ListObjAppendElement(NULL, nl, Tcl_NewObj());
	}
	return TclAnnotMake(Tcl_DuplicateObj(content), TclAnnotStateObj(
		hl > 0 ? Tcl_NewStringObj(text + hs, hl) : NULL, nl));
    }
  whole:
    return TclAnnotMake(Tcl_DuplicateObj(content),
	    Tcl_NewStringObj(text, len));
}

int
(TclIsAnnotated)(Tcl_Obj *objPtr)
{
    return TclIsAnnotated(objPtr);
}

/* Valeur typée par une référence de type, sans note : TclAnnotSettle n'a
 * rien à faire. */
int
(TclAnnotIsSettled)(Tcl_Obj *objPtr)
{
    return TclTypedRef(objPtr) != NULL;
}

/*
 * Opérande d'expr : une valeur typée int ou double (genre, nominal, famille,
 * bitarray), sans note, dont le contenu est déjà un nombre. Rend le contenu,
 * que l'exécuteur lit directement (comme TclAnnotUnwrap le ferait), ou NULL.
 */
Tcl_Obj *
TclAnnotNumericContent(Tcl_Obj *objPtr)
{
    Tcl_Obj *t, *c;
    TclType *tp;

    t = TclTypedRef(objPtr);
    if (t == NULL) {
	return NULL;
    }
    tp = TYPEREF_TP(t);
    if (tp->kind != TCLT_INT && tp->kind != TCLT_DOUBLE) {
	return NULL;
    }
    c = TclTypedContent(objPtr);
    /* 23/11 : un grand entier aussi (un bitarray de plus de 64 bits) :
     * sinon la comparaison relisait la valeur annotée, et deux grands
     * entiers se confondaient ($d == 2**150 rendait 0) */
    if (c->typePtr != &tclIntType && c->typePtr != &tclDoubleType
	    && c->typePtr != &tclBignumType) {
	return NULL;
    }
    return c;
}

/*
 * 17 décembre : une valeur typée, sans note, est un certificat : sa
 * validation contre son type a eu lieu quand elle l'a reçu, et une valeur
 * Tcl ne change pas. 1 si objPtr est une telle valeur (tpPtr, variantPtr
 * remplis), 0 sinon (une note, même nommant un type, n'est pas un
 * certificat).
 */
int
TclAnnotCertified(Tcl_Obj *objPtr, TclType **tpPtr, int *variantPtr)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(objPtr, ir_);

    if (ir == NULL || ir->n != NULL || ir->t == NULL
	    || ir->t->typePtr != &tclTypeRefObjType) {
	return 0;
    }
    *tpPtr = TYPEREF_TP(ir->t);
    *variantPtr = TYPEREF_VARIANT(ir->t);
    return 1;
}

/* 0 : pas annoté ; 1 : typé (tpPtr, variantPtr remplis) ; 2 : brut. */
int
TclAnnotInfo(Tcl_Obj *objPtr, Tcl_Obj **contentPtr, TclType **tpPtr,
	int *variantPtr, Tcl_Obj **rawTypePtr)
{
    TclAnnotView ir_[1], *ir;
    Tcl_ObjInternalRep *tir;
    Tcl_Obj *vPtr, *tPtr, *nPtr;

    ir = TclAnnotGetView(objPtr, ir_);
    if (ir == NULL) {
	return 0;
    }
    tPtr = ir->t;
    if (ir->n == NULL && tPtr != NULL && tPtr->typePtr == &tclTypeRefObjType) {
	/* Cas courant : valeur typée, sans note (appel par élément). */
	if (contentPtr != NULL) {
	    *contentPtr = ir->v;
	}
	if (tpPtr != NULL) {
	    *tpPtr = TYPEREF_TP(tPtr);
	}
	if (variantPtr != NULL) {
	    *variantPtr = TYPEREF_VARIANT(tPtr);
	}
	return 1;
    }
    vPtr = ir->v;
    TclAnnotViewTN(ir, &tPtr, &nPtr);
    if (contentPtr != NULL) {
	*contentPtr = vPtr;
    }
    if (tPtr == NULL) {
	/* Note seule : la plus récente est lue comme un nom à la consommation. */
	Tcl_Size nn = 0;

	Tcl_ListObjLength(NULL, nPtr, &nn);
	Tcl_ListObjIndex(NULL, nPtr, nn - 1, &tPtr);
    }
    tir = Tcl_FetchInternalRep(tPtr, &tclTypeRefObjType);
    if (tir != NULL) {
	if (tpPtr != NULL) {
	    *tpPtr = TYPEREF_IR_TP(tir);
	}
	if (variantPtr != NULL) {
	    *variantPtr = TYPEREF_IR_VARIANT(tir);
	}
	return 1;
    }
    if (rawTypePtr != NULL) {
	*rawTypePtr = tPtr;
    }
    return 2;
}

/*
 * Vrai si le dernier échec de TclTypeParse vient d'un caractère invalide
 * (code d'erreur TCL PARSE TYPE BADCHAR) : le texte ne peut pas être un
 * type, c'est une annotation locale. Un nom inconnu, une parenthèse non
 * fermée, etc. restent des erreurs (faute de frappe sur un type ou une
 * variante).
 */
static int
RawIsLocal(Tcl_Interp *interp)
{
    Tcl_Obj *opts, *key, *code = NULL, *last = NULL;
    Tcl_Size n;
    int isLocal = 0;

    if (interp == NULL) {
	return 0;
    }
    opts = Tcl_GetReturnOptions(interp, TCL_ERROR);
    Tcl_IncrRefCount(opts);
    key = Tcl_NewStringObj("-errorcode", -1);
    Tcl_IncrRefCount(key);
    if (Tcl_DictObjGet(NULL, opts, key, &code)
	    == TCL_OK && code != NULL
	    && Tcl_ListObjLength(NULL, code, &n) == TCL_OK && n > 0
	    && Tcl_ListObjIndex(NULL, code, n - 1, &last) == TCL_OK
	    && last != NULL) {
	isLocal = (strcmp(Tcl_GetString(last), "BADCHAR") == 0);
    }
    Tcl_DecrRefCount(key);
    Tcl_DecrRefCount(opts);
    return isLocal;
}

/*
 * Résout un argument. Quand la cible est une somme (ctx), une annotation
 * brute {nom} est d'abord lue comme un NOM DE VARIANTE (spéc. §12 : {d}5),
 * puis comme un type. Le contenu d'une annotation brute n'est pas validé.
 */
int
TclAnnotResolve(Tcl_Interp *interp, Tcl_Obj *objPtr, const TclType *ctx,
	int *statusPtr, TclType **tpPtr, int *variantPtr, Tcl_Obj **contentPtr)
{
    Tcl_Obj *vPtr, *rawPtr = NULL;
    TclType *tp = NULL;
    int variant = -1, kind, badVariant = 0;
    const char *text;
    Tcl_Size len, idx;

    *tpPtr = NULL;
    *variantPtr = -1;
    kind = TclAnnotInfo(objPtr, &vPtr, &tp, &variant, &rawPtr);
    if (kind == 0) {
	*statusPtr = TCLA_PLAIN;
	*contentPtr = objPtr;
	return TCL_OK;
    }
    *contentPtr = vPtr;
    if (kind == 1 && ctx != NULL && ctx->kind == TCLT_SUM
	    && TclAnnotNotes(objPtr) != NULL) {
	/* {d}$v : une note qui nomme une variante de la somme cible. */
	Tcl_Obj *nl = TclAnnotNotes(objPtr), *last = NULL;
	Tcl_Size nn = 0;

	Tcl_ListObjLength(NULL, nl, &nn);
	if (nn > 0 && Tcl_ListObjIndex(NULL, nl, nn - 1, &last) == TCL_OK) {
	    idx = TclAnnotLabelIndex(ctx, Tcl_GetString(last));
	    if (idx < 0 && TclAnnotBareMember(interp, ctx,
		    Tcl_GetString(last), &idx) != TCL_OK) {
		return TCL_ERROR;		/* {v}$x : membre et type */
	    }
	    if (idx >= 0 && (ctx->fields[idx].type != NULL
		    || TclSumStrict(ctx))) {	/* v16w : {none:} */
		*statusPtr = TCLA_RAW;
		*tpPtr = (TclType *) ctx;
		*variantPtr = (int) idx;
		return TCL_OK;
	    }
	}
    }
    if (kind == 1 && ctx != NULL && ctx->kind == TCLT_SUM && tp != NULL
	    && TCL_WORD_P(objPtr) && interp != NULL) {
	/* 12 décembre : {v}x écrit, v à la fois variante de ctx et type
	 * global : la variante d'abord (erreur si le type diffère) */
	if (TclAnnotBareMember(interp, ctx, tp->name, &idx) != TCL_OK) {
	    return TCL_ERROR;
	}
	if (idx >= 0) {
	    *statusPtr = TCLA_RAW;
	    *tpPtr = (TclType *) ctx;
	    *variantPtr = (int) idx;
	    return TCL_OK;
	}
    }
    if (kind == 1) {
	*statusPtr = TCLA_TYPED;
	*tpPtr = tp;
	*variantPtr = variant;
	return TCL_OK;
    }
    text = Tcl_GetStringFromObj(rawPtr, &len);
    if (len == 0) {
	*statusPtr = TCLA_EMPTY;		/* le type vide {} */
	return TCL_OK;
    }
    if (interp == NULL) {
	/*
	 * Sans interpréteur, pas de table des types (Tcl_GetNumberFromObj
	 * (NULL, ...)) : une annotation en attente se lit comme son contenu,
	 * sans validation.
	 */
	*statusPtr = TCLA_PLAIN;
	return TCL_OK;
    }
    if (ctx != NULL && ctx->kind == TCLT_SUM) {
	idx = TclAnnotLabelIndex(ctx, text);	/* {/v} (v16l) */
	if (idx < 0 && TclAnnotBareMember(interp, ctx, text, &idx)
		!= TCL_OK) {
	    return TCL_ERROR;			/* {v} : membre et type */
	}
	if (idx >= 0 && (ctx->fields[idx].type != NULL
		    || TclSumStrict(ctx))) {	/* v16w : {none:} */
	    *statusPtr = TCLA_RAW;
	    *tpPtr = (TclType *) ctx;
	    *variantPtr = (int) idx;
	    return TCL_OK;
	}
    }
    /* Val.i : le type somme Val, variante i (comme {Val}{i}). */
    {
	const char *dot = (const char *) memchr(text, '/', len);

	if (interp != NULL && dot != NULL && dot > text && dot + 1 < text + len) {
	    Tcl_Obj *saved = Tcl_GetObjResult(interp);
	    TclType *sum;

	    Tcl_IncrRefCount(saved);
	    sum = TclTypeParse(interp, text, dot - text);
	    Tcl_SetObjResult(interp, saved);	/* l'échec éventuel n'est pas une erreur */
	    Tcl_DecrRefCount(saved);

	    if (sum != NULL && sum->kind == TCLT_SUM) {
		/* v18b : S/v, S/v/w : le type de variante */
		TclType *vt;

		saved = Tcl_GetObjResult(interp);
		Tcl_IncrRefCount(saved);
		vt = TclTypeParse(interp, text, len);
		Tcl_SetObjResult(interp, saved);
		Tcl_DecrRefCount(saved);
		if (vt != NULL && vt->variantOf != NULL) {
		    *statusPtr = TCLA_RAW;
		    *tpPtr = vt;
		    *variantPtr = (int) vt->variantIdx;
		    return TCL_OK;
		}
		badVariant = 1;		/* Val.zz : pas d'indulgence */
	    }
	}
    }
    {
	/*
	 * L'appelant peut tenir la valeur à ranger dans le résultat de
	 * l'interpréteur (catch, set x [cmd]) : l'échec de l'analyse y écrit
	 * son message, et on ne le laisse pas écraser ce résultat tant qu'on
	 * ne sait pas si c'est une vraie erreur.
	 */

	Tcl_Obj *saved = NULL;

	if (interp != NULL) {
	    saved = Tcl_GetObjResult(interp);
	    Tcl_IncrRefCount(saved);
	}
	tp = TclTypeParse(interp, text, len);
	if (tp == NULL && saved != NULL && !badVariant
		&& memchr(text, '/', len) == NULL && !RawIsLocal(interp)
		&& !LastErrorCodeIs(interp, "UNKNOWN")) {
	    /* 13 décembre : pas un type, mais des notes écrites comme une
	     * tête ({b=1}x) : elles s'écrivent entre parenthèses, {(b=1)}x */
	    Tcl_Obj *lv = TclAnnotNotesParse(NULL, rawPtr);

	    if (lv != NULL && len > 1 && text[len - 1] == ':') {
		TclDiscard(lv);		/* {x:} : l'ancienne étiquette */
		Tcl_DecrRefCount(saved);
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"label {%s} is now written {/%.*s}", text,
			(int) len - 1, text));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "OLDLABEL",
			(char *) NULL);
		return TCL_ERROR;
	    }
	    if (lv != NULL) {
		TclDiscard(lv);
		Tcl_DecrRefCount(saved);
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"notes are now written in parentheses: {%s} is now "
			"written {(%s)}", text, text));
		Tcl_SetErrorCode(interp, "TCL", "NOTE", "OLDFORM",
			(char *) NULL);
		return TCL_ERROR;
	    }
	}
	if (tp == NULL && saved != NULL && (RawIsLocal(interp)
		|| (!badVariant && LastErrorCodeIs(interp, "UNKNOWN")))) {
	    /*
	     * 13 décembre : un nom qui n'est pas un type est une erreur
	     * (règle stricte) ; une note s'écrit entre parenthèses, {(nom)}.
	     */
	    if (!RawIsLocal(interp)) {
		Tcl_DecrRefCount(saved);
		return TCL_ERROR;	/* unknown type "nom" */
	    }
	    /*
	     * Annotation LOCALE ({-v}, {what?}) : un caractère que la grammaire
	     * des types refuse, donc jamais un type ni un nom de variante. Elle
	     * s'adresse à la commande appelée, pas à la variable qui rangera la
	     * valeur : on la laisse de côté et on garde le contenu.
	     */

	    Tcl_SetObjResult(interp, saved);
	    Tcl_DecrRefCount(saved);
	    *statusPtr = TCLA_PLAIN;
	    return TCL_OK;
	}
	if (saved != NULL) {
	    Tcl_DecrRefCount(saved);
	}
    }
    if (tp == NULL) {
	return TCL_ERROR;
    }
    *statusPtr = TCLA_RAW;
    *tpPtr = tp;
    return TCL_OK;
}

/* --------------------------------------------------------------------
 * Déballage strict, appelé par les fonctions de conversion du noyau
 * -------------------------------------------------------------------- */

static int
KindAllows(TclTypeKind kind, int want)
{
    switch (want) {
    case TCLWANT_STRING:	return 1;
    /* EIAS : une chaîne (string, littéral d'énumération, nominal sur
     * string) se lit comme un nombre si son texte en est un ; la
     * conversion qui suit échoue avec le message habituel sinon. */
    case TCLWANT_NUMBER:
    case TCLWANT_DOUBLE:	/* élargissement sans shimmering */
	return kind == TCLT_INT || kind == TCLT_DOUBLE || kind == TCLT_STRING;
    case TCLWANT_INT:		return kind == TCLT_INT || kind == TCLT_STRING;
    case TCLWANT_BOOL:		return kind == TCLT_INT || kind == TCLT_DOUBLE
				|| kind == TCLT_STRING;
    case TCLWANT_LIST:		return kind == TCLT_LIST;
    case TCLWANT_DICT:		return kind == TCLT_DICT;
    default:			return 0;
    }
}

static const char *const wantNames[] = {
    "number", "integer", "floating-point number", "boolean", "list", "dict",
    "string"
};

/*
 * Genre EFFECTIF d'un type pour les conversions du noyau.
 *
 * Une somme n'est pas un genre de valeur : c'est la variante COURANTE qui
 * décide de ce qu'on peut faire du contenu. Un "num" défini par
 * "double, int" contenant 5 se comporte comme un int, et contenant 5.5
 * comme un double. On descend donc dans la variante, et, si elle est
 * elle-même une somme, on cherche la sous-variante en validant le contenu.
 *
 *   - variante typée      : le genre de son type ;
 *   - variante littérale  : une énumération est une chaîne ;
 *   - variante inconnue   : on rend TCLT_SUM, qui n'autorise rien.
 *
 * Le contenu est déjà valide : la recherche de sous-variante ne peut pas
 * échouer, et se fait sans message (interp == NULL).
 */

TclTypeKind
TclAnnotEffectiveKind(const TclType *tp, int variant, Tcl_Obj *content)
{
    int depth;

    for (depth = 0; tp->kind == TCLT_SUM && depth < 16; depth++) {
	const TclTypeField *f;

	if (TclSumTagged(tp)) {
	    /* v16w : "v charge" est un conteneur de deux éléments (la
	     * variante, la charge) ; une variante littérale, un scalaire */
	    int vv = TclSumDecode(tp, content, NULL);

	    return (vv >= 0 && tp->fields[vv].type == NULL) ? TCLT_STRING
		    : TCLT_PRODUCT;
	}

	if (variant < 0 || variant >= tp->nfields) {
	    return TCLT_SUM;
	}
	f = &tp->fields[variant];
	if (f->type == NULL) {
	    return TCLT_STRING;			/* littéral d'énumération */
	}
	tp = f->type;
	variant = -1;
	if (tp->kind == TCLT_SUM && TclTypeValidate(NULL, tp, content, -1,
		&variant) != TCL_OK) {
	    return TCLT_SUM;
	}
    }
    return tp->kind;
}

/*
 * À appeler en tête de chaque fonction de conversion du noyau (nombres,
 * booléens, listes, dicts, chaînes Unicode, octets) :
 *
 *	if (TclAnnotUnwrap(interp, objPtr, TCLWANT_INT, &objPtr) != TCL_OK) {
 *	    return TCL_ERROR;
 *	}
 *
 * Contenu du type demandé : on le renvoie. Autre type : erreur.
 * Pour une somme, le type demandé est comparé à celui de la variante
 * courante (voir TclAnnotEffectiveKind).
 * Vue chaîne : toujours permise, sans toucher à la représentation.
 * Un objet non annoté est renvoyé tel quel.
 */
int
TclAnnotUnwrap(Tcl_Interp *interp, Tcl_Obj *objPtr, int want,
	Tcl_Obj **contentPtr)
{
    int status, variant;
    TclType *tp;
    Tcl_Obj *content;

    {
	/* Le cas courant : un scalaire typé sans note (un double lu par
	 * chemin, un int) ; son genre suffit, sans résolution. */
	TclAnnotView ir_[1], *ir = TclAnnotGetView(objPtr, ir_);
	Tcl_Obj *t, *n;

	if (ir != NULL) {
	    TclAnnotViewTN(ir, &t, &n);
	    if (n == NULL && t != NULL && TclAnnotIsTypeRef(t)) {
		TclType *ft = TYPEREF_IR_TP(Tcl_FetchInternalRep(t,
			&tclTypeRefObjType));

		if ((ft->kind == TCLT_INT || ft->kind == TCLT_DOUBLE
			|| ft->kind == TCLT_STRING) && KindAllows(ft->kind, want)) {
		    *contentPtr = ir->v;
		    return TCL_OK;
		}
	    }
	}
    }
    if (TclAnnotResolve(interp, objPtr, NULL, &status, &tp, &variant,
	    &content) != TCL_OK) {
	return TCL_ERROR;
    }
    if (want != TCLWANT_LIST && TclIsCompact(content)) {
	/* une conversion (chaîne, dict...) se fait sur une copie : V reste
	 * en cases */
	content = TclCompactConv(content);
    }
    *contentPtr = content;
    if (status == TCLA_PLAIN || status == TCLA_EMPTY
	    || want == TCLWANT_STRING) {
	return TCL_OK;
    }
    if (status == TCLA_RAW) {
	/* On valide, et pour une somme la validation désigne la variante. */

	variant = -1;
	if (TclTypeValidate(interp, tp, content, -1, &variant) != TCL_OK) {
	    return TCL_ERROR;
	}
    }
    /*
     * Un produit d'UN SEUL champ se lit comme ce champ pour les conversions
     * scalaires (nombre, entier, flottant, booléen) : {{int}i} qui vaut 5
     * est le nombre 5. Le contenu rendu est le champ lui-même, pour ne pas
     * convertir la liste V. (Sa vue liste, elle, est la liste de ses champs.)
     */
    if (want != TCLWANT_LIST && want != TCLWANT_DICT) {
	int depth;

	for (depth = 0; depth < 16; depth++) {
	    const TclType *et = tp;
	    Tcl_Obj *field;

	    if (et->kind == TCLT_SUM && variant >= 0
		    && variant < (int) et->nfields
		    && et->fields[variant].type != NULL) {
		et = et->fields[variant].type;
	    }
	    if (et->kind != TCLT_PRODUCT || et->nfields != 1
		    || et->fields[0].type == NULL
		    || Tcl_ListObjIndex(NULL, content, 0, &field) != TCL_OK
		    || field == NULL) {
		break;
	    }
	    tp = et->fields[0].type;
	    content = TCL_ANNOT_CONTENT(field);
	    variant = -1;
	    if (tp->kind == TCLT_SUM
		    && TclTypeValidate(NULL, tp, content, -1, &variant)
			    != TCL_OK) {
		break;
	    }
	    *contentPtr = content;
	}
    }
    if (!KindAllows(TclAnnotEffectiveKind(tp, variant, content), want)) {
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "can't use %s value as %s", tp->name, wantNames[want]));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "STRICT", (char *) NULL);
	}
	return TCL_ERROR;
    }
    return TCL_OK;
}

/* --------------------------------------------------------------------
 * Annotation à l'exécution (mot {T}$x, {T}[cmd], {T}"...$x...")
 * --------------------------------------------------------------------
 *
 * Appelée par INST_ANNOTATE et par TclSubstTokens, quand le suffixe d'un
 * mot annoté contient une substitution : la valeur n'est connue qu'ici.
 *
 *   {}$x        type vide : le type est retiré (annotation brute vide).
 *   {T}$typed   T se résout : cast explicite de la valeur typée (§7).
 *   {T}$plain   T se résout : la valeur est validée et typée tout de
 *               suite.
 *   {nom}...    T ne se résout pas (nom de variante d'une somme, ou type
 *               pas encore défini) : annotation BRUTE, résolue à la
 *               consommation, dans le contexte de la cible.
 *
 * Une annotation littérale ({int}5) ne passe pas par ici : elle est
 * fabriquée à la compilation, toujours brute (les types peuvent ne pas
 * exister encore).
 */
static int AnnotateCore(Tcl_Interp *interp, Tcl_Obj *typeText,
	Tcl_Obj *value, Tcl_Obj **resultPtr);
static int ExplicitUnknown(Tcl_Interp *interp, Tcl_Obj *textObj);

int
TclAnnotateValue(Tcl_Interp *interp, Tcl_Obj *typeText, Tcl_Obj *value,
	Tcl_Obj **resultPtr)
{
    Tcl_Obj *notes;
    Tcl_Obj *tt = TclAnnotSubstText(interp, typeText);	/* v18j */
    Tcl_Obj *sect = NULL, *held = NULL;
    Tcl_Size tl, hs = 0, hl = 0;
    const char *ts;
    int rc;

    if (tt == NULL) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(tt);
    ts = Tcl_GetStringFromObj(tt, &tl);
    if (TclAnnotSections(NULL, ts, tl, &hs, &hl, &sect) == 1) {
	/* 13 décembre : {{T}(forêt)}$x : les notes sont des données, posées
	 * d'abord ; la tête T s'annote ensuite comme d'habitude */
	if (sect != NULL) {
	    Tcl_Obj *pair[2], *one, *texts;

	    pair[0] = Tcl_NewBooleanObj(1);
	    pair[1] = sect;
	    one = Tcl_NewListObj(2, pair);
	    texts = Tcl_NewListObj(1, &one);
	    Tcl_IncrRefCount(texts);
	    held = TclAnnotAddNotes(interp, value, texts);
	    Tcl_DecrRefCount(texts);
	    Tcl_IncrRefCount(held);
	    value = held;
	}
	if (hl == 0) {
	    Tcl_DecrRefCount(tt);
	    *resultPtr = (held != NULL) ? held : value;
	    if (held != NULL) {
		held->refCount--;	/* rendu sans référence */
	    }
	    return TCL_OK;
	}
	{
	    Tcl_Obj *h = Tcl_NewStringObj(ts + hs, hl);

	    Tcl_DecrRefCount(tt);
	    tt = h;
	    Tcl_IncrRefCount(tt);
	}
    }
    notes = TclAnnotNotes(value);
    rc = AnnotateCore(interp, tt, value, resultPtr);
    if (rc == TCL_OK && hl > 0 && hl < tl) {
	/* 6 décembre : {X{}}$v, {X{ }n}$v : X est un type, explicite ; il
	 * est posé tout de suite (validé, sans conversion) */
	TclType *xt;
	int xv, cls = TclAnnotClassify(interp, tt, NULL, &xt, &xv);

	if (cls == ANN_UNKNOWN) {
	    TclDiscard(*resultPtr);
	    rc = ExplicitUnknown(interp, tt);
	} else if (cls == ANN_TYPE) {
	    Tcl_Obj *typed = NULL;

	    Tcl_IncrRefCount(*resultPtr);
	    rc = TclAnnotSettle(interp, *resultPtr, NULL, 0, &typed);
	    if (rc == TCL_OK) {
		Tcl_IncrRefCount(typed);
	    }
	    Tcl_DecrRefCount(*resultPtr);
	    if (rc == TCL_OK) {
		typed->refCount--;
		*resultPtr = typed;
	    }
	}
    }
    Tcl_DecrRefCount(tt);
    if (rc != TCL_OK) {
	if (held != NULL) {
	    Tcl_DecrRefCount(held);
	}
	return TCL_ERROR;
    }

    if (notes != NULL && *resultPtr != value
	    && TclAnnotNotes(*resultPtr) == NULL) {
	/* Le cast ne touche pas aux notes. */
	Tcl_Obj *r2 = AnnotWithNotes(*resultPtr, notes);

	if (r2 != *resultPtr) {
	    TclDiscard(*resultPtr);
	    *resultPtr = r2;
	}
    }
    if (held != NULL) {
	if (*resultPtr == held) {
	    held->refCount--;		/* rendu sans référence */
	} else {
	    Tcl_DecrRefCount(held);
	}
    }
    return TCL_OK;
}

static int
AnnotateCore(Tcl_Interp *interp, Tcl_Obj *typeText, Tcl_Obj *value,
	Tcl_Obj **resultPtr)
{
    Tcl_Size len;
    int kind;
    Tcl_Obj *vcontent = NULL;

    (void) Tcl_GetStringFromObj(typeText, &len);
    kind = TclAnnotInfo(value, &vcontent, NULL, NULL, NULL);
    if (kind == 0) {
	vcontent = value;
    }
    if (len == 0) {
	/*
	 * {}$x : marque « type vide ». Un constructeur qui la reçoit retire
	 * le type résolu et garde la pile ; tout autre lecteur voit le
	 * contenu nu (type et pile effacés).
	 */
	*resultPtr = AnnotClearType(value);
	return TCL_OK;
    }
    if (TclAnnotClassify(interp, typeText, NULL, NULL, NULL) == ANN_LOCAL) {
	const char *lt = Tcl_GetString(typeText);

	if (TclLabelIs(lt, len)) {
	    /* {/nom}$x (v16l, v18a) : une étiquette, au sommet de la pile ; la
	     * valeur garde son type et ses notes, le constructeur lit et
	     * retire l'étiquette. */
	    *resultPtr = AnnotAddNote(value, typeText);
	    return TCL_OK;
	}
	/* {-v} : locale (les appelants internes ; un mot écrit passe par
	 * TclAnnotateWord, l'enveloppe de mot) */
	*resultPtr = TclNewRawAnnotation(typeText, vcontent);
	return TCL_OK;
    }
    /*
     * Hors constructeur, une annotation ne valide ni ne caste rien, même
     * si elle nomme un type connu : elle est empilée. Le premier
     * constructeur que la valeur traverse la résoudra (TclAnnotSettle).
     */
    *resultPtr = AnnotAddNote(value, typeText);
    return TCL_OK;
}

/* --------------------------------------------------------------------
 * Le résolveur des constructeurs
 * -------------------------------------------------------------------- */

/* Dernier élément du code d'erreur de l'interpréteur (objet à libérer), ou
 * NULL. */
static int
LastErrorCodeIs(Tcl_Interp *interp, const char *what)
{
    Tcl_Obj *opts, *key, *code = NULL, *last = NULL;
    Tcl_Size n;
    int is = 0;

    if (interp == NULL) {
	return 0;
    }
    opts = Tcl_GetReturnOptions(interp, TCL_ERROR);
    Tcl_IncrRefCount(opts);
    key = Tcl_NewStringObj("-errorcode", -1);
    Tcl_IncrRefCount(key);
    if (Tcl_DictObjGet(NULL, opts, key, &code) == TCL_OK && code != NULL
	    && Tcl_ListObjLength(NULL, code, &n) == TCL_OK && n > 0
	    && Tcl_ListObjIndex(NULL, code, n - 1, &last) == TCL_OK
	    && last != NULL) {
	is = (strcmp(Tcl_GetString(last), what) == 0);
    }
    Tcl_DecrRefCount(key);
    Tcl_DecrRefCount(opts);
    return is;
}

/*
 * Ce que désigne le texte d'une annotation, sans toucher au résultat de
 * l'interpréteur (sauf ANN_BAD, qui y laisse le message d'erreur) :
 *   ANN_TYPE    : un type connu (*tpPtr), éventuellement une variante
 *                 désignée par Val.i (*variantPtr) ;
 *   ANN_VARIANT : un nom de variante de la somme ctx (*variantPtr) ;
 *   ANN_UNKNOWN : un nom pas (encore) défini, list.zz... : une note ;
 *   ANN_LOCAL   : un caractère que les noms refusent ({-v}, {what?}) ;
 *   ANN_BAD     : un texte de type mal formé (int( ...).
 */

/*
 * Le classement d'un texte d'annotation (type, local, inconnu), gardé dans
 * l'objet texte lui-même : « point » dans « A is point = $a », littéral du
 * bytecode, n'est analysé qu'une fois. Valable pour la même table de types
 * (interp, uid) à la même génération (tout type def la change).
 */
typedef struct AnnotClass {
    Tcl_Interp *interp;
    size_t uid, gen;
    int res, variant;
    TclType *tp;
} AnnotClass;

static Tcl_FreeInternalRepProc FreeAnnotClass;
static Tcl_DupInternalRepProc DupAnnotClass;

static const Tcl_ObjType annotClassType = {
    "annotclass", FreeAnnotClass, DupAnnotClass, NULL, NULL, TCL_OBJTYPE_V0
};

static void
FreeAnnotClass(Tcl_Obj *objPtr)
{
    Tcl_Free(objPtr->internalRep.twoPtrValue.ptr1);
    objPtr->typePtr = NULL;
}

static void
DupAnnotClass(Tcl_Obj *srcPtr, Tcl_Obj *dupPtr)
{
    AnnotClass *c = (AnnotClass *) Tcl_Alloc(sizeof(AnnotClass));
    Tcl_ObjInternalRep ir;

    *c = *(AnnotClass *) srcPtr->internalRep.twoPtrValue.ptr1;
    ir.twoPtrValue.ptr1 = c;
    ir.twoPtrValue.ptr2 = NULL;
    Tcl_StoreInternalRep(dupPtr, &annotClassType, &ir);
}

static int ClassifyAnnotRaw(Tcl_Interp *interp, Tcl_Obj *textObj,
	TclType **tpPtr, int *variantPtr);

int
TclAnnotClassify(Tcl_Interp *interp, Tcl_Obj *textObj, const TclType *ctx,
	TclType **tpPtr, int *variantPtr)
{
    Tcl_Size len, idx;
    const char *text = Tcl_GetStringFromObj(textObj, &len);
    TclType *tp = NULL;

    if (tpPtr != NULL) {
	*tpPtr = NULL;
    }
    if (variantPtr != NULL) {
	*variantPtr = -1;
    }
    if (ctx != NULL && ctx->kind == TCLT_SUM) {
	idx = TclAnnotLabelIndex(ctx, text);	/* {/v} (v16l) */
	if (idx >= 0 && (ctx->fields[idx].type != NULL
		    || TclSumStrict(ctx))) {	/* v16w : {none:} */
	    if (variantPtr != NULL) {
		*variantPtr = (int) idx;
	    }
	    return ANN_VARIANT;
	}
    }
    if (interp == NULL) {
	return ANN_UNKNOWN;
    }
    {
	size_t uid, gen;
	AnnotClass *c;
	int r, v = -1;

	if (!TclTypesGeneration(interp, &uid, &gen)) {
	    return ClassifyAnnotRaw(interp, textObj, tpPtr, variantPtr);
	}
	c = (textObj->typePtr == &annotClassType)
		? (AnnotClass *) textObj->internalRep.twoPtrValue.ptr1 : NULL;
	if (c != NULL && c->interp == interp && c->uid == uid
		&& c->gen == gen) {
	    if (tpPtr != NULL) {
		*tpPtr = c->tp;
	    }
	    if (variantPtr != NULL) {
		*variantPtr = c->variant;
	    }
	    return c->res;
	}
	(void) text;
	(void) len;
	r = ClassifyAnnotRaw(interp, textObj, &tp, &v);
	/* gardé si le texte a sa chaîne (il la garde : pas de mise à jour
	 * de chaîne pour ce type) et si le classement est sûr */
	if (r != ANN_BAD && textObj->bytes != NULL
		&& (textObj->typePtr == NULL
		    || textObj->typePtr == &annotClassType
		    || textObj->typePtr->updateStringProc != NULL)) {
	    if (c == NULL) {
		Tcl_ObjInternalRep ir;

		c = (AnnotClass *) Tcl_Alloc(sizeof(AnnotClass));
		ir.twoPtrValue.ptr1 = c;
		ir.twoPtrValue.ptr2 = NULL;
		Tcl_StoreInternalRep(textObj, &annotClassType, &ir);
	    }
	    c->interp = interp;
	    c->uid = uid;
	    c->gen = gen;
	    c->res = r;
	    c->variant = v;
	    c->tp = tp;
	}
	if (tpPtr != NULL) {
	    *tpPtr = tp;
	}
	if (variantPtr != NULL) {
	    *variantPtr = v;
	}
	return r;
    }
}

/* Le type que nomme un texte d'annotation (classement en cache), ou NULL
 * (note, local, variante, invalide). */
TclType *
TclAnnotTypeOf(Tcl_Interp *interp, Tcl_Obj *textObj)
{
    TclType *tp = NULL;
    int v = -1;

    if (TclAnnotClassify(interp, textObj, NULL, &tp, &v) != ANN_TYPE) {
	return NULL;
    }
    if (v >= 0) {
	/* v18b : {S/v}x déclare une variable de type S/v */
	return (tp != NULL && tp->kind == TCLT_SUM && v < tp->nfields)
		? TclTypeVariantOf(tp, v, NULL) : NULL;
    }
    return tp;
}

/*
 * 6 décembre : la forme {T@notes} est retirée (les notes s'écrivent dans une
 * section : {T{ }notes}). Rend la position du @ du premier niveau (> 0) d'un
 * texte écrit à l'ancienne, pour le dire, ou -1 ({@step}, une note
 * d'instrument, garde son sens). Le T de l'ancienne forme est un nom de type :
 * sans lettre avant le @ ({>@}, {2>@}, les redirections d'exec, TIP 1 § 4),
 * ce n'en est pas une.
 */
Tcl_Size
TclAnnotLegacyAt(const char *text, Tcl_Size len)
{
    Tcl_Size i;
    int depth = 0, letter = 0;

    for (i = 0; i < len; i++) {
	if (isalpha(UCHAR(text[i])) || (text[i] & 0x80)) {
	    letter = 1;
	}
	if (text[i] == '{' || text[i] == '(') {
	    depth++;
	} else if (text[i] == '}' || text[i] == ')') {
	    depth--;
	} else if (text[i] == '"') {
	    return -1;
	} else if (text[i] == '@' && depth == 0) {
	    return (i > 0 && letter) ? i : -1;
	}
    }
    return -1;
}

void
TclAnnotLegacyQualifiedError(Tcl_Interp *interp, const char *text,
	Tcl_Size len, Tcl_Size slash)
{
    if (interp != NULL) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("annotation \"%.*s\": the "
		"qualified label {P/field} is no longer supported, write {%.*s}",
		(int) len, text, (int) (len - slash), text + slash));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "LEGACY", (char *) NULL);
    }
}

/* Un texte P/f dont P est un produit (l'ancienne étiquette qualifiée) :
 * la position du / (> 0), ou -1. */
static Tcl_Size
LegacyQualified(Tcl_Interp *interp, const char *text, Tcl_Size len)
{
    const char *slash = (const char *) memchr(text, '/', len);
    Tcl_InterpState st;
    TclType *p;

    if (slash == NULL || slash == text || slash + 1 >= text + len
	    || interp == NULL) {
	return -1;
    }
    st = Tcl_SaveInterpState(interp, TCL_OK);
    p = TclTypeParse(interp, text, slash - text);
    Tcl_RestoreInterpState(interp, st);
    return (p != NULL && p->kind == TCLT_PRODUCT) ? slash - text : -1;
}

void
TclAnnotLegacyAtError(Tcl_Interp *interp, const char *text, Tcl_Size len,
	Tcl_Size at)
{
    if (interp != NULL) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("annotation \"%.*s\": the "
		"form {T@notes} is no longer supported, write {{%.*s}(%.*s)}",
		(int) len, text, (int) at, text, (int) (len - at - 1),
		text + at + 1));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "LEGACY", (char *) NULL);
    }
}

/* Le classement sans cache (ni contexte) : type, variante S/v, local,
 * inconnu ou invalide. */
static int
ClassifyAnnotRaw(Tcl_Interp *interp, Tcl_Obj *textObj, TclType **tpPtr,
	int *variantPtr)
{
    Tcl_Size len;
    const char *text = Tcl_GetStringFromObj(textObj, &len);
    Tcl_InterpState saved;
    TclType *tp;
    int res;

    if (tpPtr != NULL) {
	*tpPtr = NULL;
    }
    if (variantPtr != NULL) {
	*variantPtr = -1;
    }
    if (memchr(text, '@', len) != NULL) {
	Tcl_Size at = TclAnnotLegacyAt(text, len);

	if (at > 0) {
	    TclAnnotLegacyAtError(interp, text, len, at);	/* {T@notes} retirée */
	    return ANN_BAD;
	}
    }
    if (len > 1 && text[0] == '@') {
	/* v16y : une note d'instrument ({@step}, {@trace}...) : jamais un
	 * type ("@" n'entre pas dans un nom), elle suit la valeur comme une
	 * note et sert au mode de mise au point (type debug) */
	Tcl_Size k;

	for (k = 1; k < len && (isalnum(UCHAR(text[k])) || text[k] == '_'
		|| text[k] == '.' || (text[k] & 0x80)); k++) {
	}
	if (k == len) {
	    return ANN_UNKNOWN;	/* @trace, @capteur.trace (13 déc.) */
	}
    }
    /* Tout l'état (résultat, errorCode, errorInfo) : une analyse qui échoue
     * ne doit rien laisser derrière elle. */
    saved = Tcl_SaveInterpState(interp, TCL_OK);
    /* Val.i : la somme Val, variante i. */
    {
	const char *dot = (const char *) memchr(text, '/', len);

	if (dot != NULL && dot > text && dot + 1 < text + len) {
	    TclType *sum = TclTypeParse(interp, text, dot - text);

	    if (sum != NULL && sum->kind == TCLT_SUM) {
		/* v18b : S/v, S/v/w : un type de variante ; Val/zz, Val
		 * connu : une faute sur la variante, pas une note */
		TclType *vt = TclTypeParse(interp, text, len);

		Tcl_RestoreInterpState(interp, saved);
		if (vt == NULL) {
		    return ANN_BAD;
		}
		if (tpPtr != NULL) {
		    *tpPtr = vt;
		}
		return ANN_TYPE;
	    }
	    if (sum != NULL && sum->kind == TCLT_PRODUCT) {
		/* P/f : l'étiquette qualifiée est retirée (6 décembre) ; le
		 * receveur nomme le produit, {/f} suffit */
		Tcl_RestoreInterpState(interp, saved);
		TclAnnotLegacyQualifiedError(interp, text, len, dot - text);
		return ANN_BAD;
	    }
	}
    }
    tp = TclTypeParse(interp, text, len);
    if (tp != NULL) {
	res = ANN_TYPE;
	if (tpPtr != NULL) {
	    *tpPtr = tp;
	}
    } else if (LastErrorCodeIs(interp, "BADCHAR")) {
	res = ANN_LOCAL;
    } else if (LastErrorCodeIs(interp, "UNKNOWN")
	    || LastErrorCodeIs(interp, "RESERVED")) {
	res = ANN_UNKNOWN;
    } else {
	res = ANN_BAD;		/* l'appelant refait l'analyse pour le message */
    }
    Tcl_RestoreInterpState(interp, saved);
    if (res == ANN_BAD && memchr(text, '/', len) == NULL) {
	/* 6 décembre : pas un type, mais des notes lisibles ({b=1}x,
	 * {a.(b,c)}x) : une note, comme un nom inconnu */
	Tcl_Obj *lv = TclAnnotNotesParse(NULL, textObj);

	if (lv != NULL) {
	    TclDiscard(lv);
	    res = ANN_UNKNOWN;
	}
    }
    return res;
}

/* Le dernier élément du code d'erreur est-il WHAT ? (BADCHAR, UNKNOWN) */
int
TclAnnotErrorCodeIs(Tcl_Interp *interp, const char *what)
{
    return LastErrorCodeIs(interp, what);
}

/* Valeur A' = valeur avec typeText empilé (la plus récente). */
Tcl_Obj *
TclAnnotPush(Tcl_Obj *value, Tcl_Obj *typeText)
{
    return AnnotAddNote(value, typeText);
}

int
TclAnnotIsCleared(Tcl_Obj *objPtr)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(objPtr, ir_);
    Tcl_Obj *t, *n;
    Tcl_Size len;

    if (ir == NULL) {
	return 0;
    }
    TclAnnotViewTN(ir, &t, &n);
    if (t == NULL || TclAnnotIsTypeRef(t)) {
	return 0;
    }
    Tcl_GetStringFromObj(t, &len);
    return len == 0;
}

/*
 * La pile complète d'une valeur, constructeur compris : un texte brut non
 * vide (annotation littérale {int}5) en est le fond, puis les notes.
 * withCleared : garder la pile sous une marque {} (lecture d'un
 * constructeur) ; sinon une valeur marquée n'a pas de pile.
 */
/*
 * v16m (piste B) : une annotation expire après la commande qui reçoit le mot.
 * Les notes expirées restent dans N, sous une marque (un élément vide) : ce
 * sont des métadonnées, affichées, jamais résolues. Seules les notes au-dessus
 * de la dernière marque sont en attente.
 */
static Tcl_Size
FreshStart(Tcl_Obj *n)
{
    Tcl_Obj **elv;
    Tcl_Size nn, i, el;

    if (n == NULL || Tcl_ListObjGetElements(NULL, n, &nn, &elv) != TCL_OK) {
	return 0;
    }
    for (i = nn - 1; i >= 0; i--) {
	(void) Tcl_GetStringFromObj(elv[i], &el);
	if (el == 0) {
	    return i + 1;
	}
    }
    return 0;
}

static Tcl_Obj *
PendingOf(Tcl_Obj *objPtr, int withCleared)
{
    return TclAnnotPendingOfEx(objPtr, withCleared, 0);
}

/* all : aussi les notes expirées (affichage, note get). */
Tcl_Obj *
TclAnnotPendingOfEx(Tcl_Obj *objPtr, int withCleared, int all)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(objPtr, ir_);
    Tcl_Obj *t, *n, *res, **elv;
    Tcl_Size len, nn, i;

    res = Tcl_NewListObj(0, NULL);
    if (ir == NULL) {
	return res;
    }
    TclAnnotViewTN(ir, &t, &n);
    if (t != NULL && !TclAnnotIsTypeRef(t)) {
	Tcl_GetStringFromObj(t, &len);
	if (len == 0 && !withCleared) {
	    return res;
	}
	if (len > 0) {
	    Tcl_ListObjAppendElement(NULL, res, Tcl_DuplicateObj(t));
	}
    }
    if (n != NULL && Tcl_ListObjGetElements(NULL, n, &nn, &elv) == TCL_OK) {
	for (i = all ? 0 : FreshStart(n); i < nn; i++) {
	    Tcl_Size el;

	    (void) Tcl_GetStringFromObj(elv[i], &el);
	    if (el > 0) {
		Tcl_ListObjAppendElement(NULL, res, Tcl_DuplicateObj(elv[i]));
	    }
	}
    }
    return res;
}

Tcl_Obj *
TclAnnotPending(Tcl_Obj *objPtr)
{
    return PendingOf(objPtr, 0);
}

/*
 * La valeur sans son annotation EN ATTENTE la plus récente (la dernière note,
 * ou le texte brut d'une annotation littérale s'il n'y a pas de note) ;
 * *topPtr reçoit ce texte (non possédé, vivant tant que src l'est). NULL si
 * la valeur n'a pas d'annotation en attente. Sert aux étiquettes de champ
 * d'un constructeur de produit : set {paire}p {nom}jean {age}12.
 */
/* v18b : {S}{/v/w}x : une chaîne d'étiquettes sous le type d'une somme ;
 * le type devient S/v/w (la charge restreinte). Rien à faire pour {/v}. */
static int
SettleLabelChain(Tcl_Interp *interp, TclType **tpPtr, Tcl_Obj *label)
{
    Tcl_Size l;
    const char *t = Tcl_GetStringFromObj(label, &l);
    TclType *vt;

    if (l < 2 || memchr(t + 1, '/', l - 1) == NULL) {
	return TCL_OK;
    }
    vt = TclTypeMember(interp, NULL, *tpPtr, t, l);
    if (vt == NULL) {
	return TCL_ERROR;
    }
    *tpPtr = vt;
    return TCL_OK;
}

/* v18a : une ancienne étiquette {nom:} en attente sur la valeur : erreur
 * (message de TclTypeParse, qui donne {/nom}). */
int
TclAnnotCheckOldLabel(Tcl_Interp *interp, Tcl_Obj *objPtr)
{
    Tcl_Obj *pd, **elv;
    Tcl_Size n, i, l;
    int code = TCL_OK;

    if (!TclIsAnnotated(objPtr)) {
	return TCL_OK;
    }
    pd = TclAnnotPending(objPtr);
    Tcl_IncrRefCount(pd);
    if (Tcl_ListObjGetElements(NULL, pd, &n, &elv) == TCL_OK) {
	for (i = 0; i < n && code == TCL_OK; i++) {
	    const char *t = Tcl_GetStringFromObj(elv[i], &l);

	    if (TclLabelIsOld(t, l) && TclTypeParse(interp, t, l) == NULL
		    && TclAnnotErrorCodeIs(interp, "OLDLABEL")) {
		code = TCL_ERROR;
	    }
	}
    }
    Tcl_DecrRefCount(pd);
    return code;
}

/*
 * v18b : la charge d'une somme qui est elle-même une valeur d'une somme
 * garde sa variante : type get l'écrit à la suite (mesure/some/celsius).
 */
void
TclAppendPayloadChain(Tcl_Obj *res, const TclType *tp, int variant,
	Tcl_Obj *content)
{
    int depth;

    for (depth = 0; depth < 32; depth++) {
	TclType *it = NULL, *root;
	int iv = -1;
	Tcl_Obj *ic = NULL;
	Tcl_DString ds;

	if (tp == NULL || tp->kind != TCLT_SUM || variant < 0
		|| variant >= tp->nfields || content == NULL) {
	    return;
	}
	if (tp->variantOf != NULL && tp->fields[variant].type != NULL
		&& tp->fields[variant].type->variantOf != NULL) {
	    return;			/* S/v/w : le nom le dit déjà */
	}
	if (TclAnnotInfo(content, &ic, &it, &iv, NULL) != 1 || it == NULL
		|| it->kind != TCLT_SUM || iv < 0 || iv >= it->nfields
		|| TclTypeSumRoot(it) == TclTypeSumRoot(tp)) {
	    return;
	}
	root = TclTypeSumRoot(it);
	if (it->variantOf != NULL) {
	    /* S/v (ou S/v/w) : la suite de son nom */
	    Tcl_AppendToObj(res, it->name + strlen(root->name), -1);
	} else {
	    Tcl_DStringInit(&ds);
	    Tcl_DStringAppend(&ds, "/", 1);
	    TclTypeAppendMemberName(&ds, it->fields[iv].name != NULL
		    ? Tcl_GetString(it->fields[iv].name)
		    : it->fields[iv].literal != NULL
		    ? Tcl_GetString(it->fields[iv].literal) : "?");
	    Tcl_AppendToObj(res, Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
	    Tcl_DStringFree(&ds);
	}
	tp = it;
	variant = iv;
	content = ic;
    }
}

/* v18a : une ancienne étiquette {nom:} est-elle en attente ? (sans
 * interpréteur : le texte seul) */
static int
TclAnnotHasOldLabel(Tcl_Obj *objPtr)
{
    Tcl_Obj *pd = TclAnnotPending(objPtr), **elv;
    Tcl_Size n, i, l;
    int found = 0;

    Tcl_IncrRefCount(pd);
    if (Tcl_ListObjGetElements(NULL, pd, &n, &elv) == TCL_OK) {
	for (i = 0; i < n && !found; i++) {
	    const char *t = Tcl_GetStringFromObj(elv[i], &l);

	    found = TclLabelIsOld(t, l);
	}
    }
    Tcl_DecrRefCount(pd);
    return found;
}

/* v16l : la première étiquette {/nom} encore en attente sur la valeur, ou
 * NULL (texte possédé par l'appelant, à libérer). */
Tcl_Obj *
TclAnnotLabelOf(Tcl_Obj *objPtr)
{
    Tcl_Obj *pd, **elv, *res = NULL;
    Tcl_Size n, i, l;

    if (TclAnnotIsSettled(objPtr)) {
	return NULL;			/* v18m : sans note, pas d'étiquette */
    }
    pd = PendingOf(objPtr, 0);
    Tcl_IncrRefCount(pd);
    if (Tcl_ListObjGetElements(NULL, pd, &n, &elv) == TCL_OK) {
	for (i = 0; i < n && res == NULL; i++) {
	    const char *t = Tcl_GetStringFromObj(elv[i], &l);

	    if (TclLabelIs(t, l)) {
		res = elv[i];
		Tcl_IncrRefCount(res);
	    }
	}
    }
    Tcl_DecrRefCount(pd);
    return res;
}

/* Annotation qui ne nomme rien de connu (ni type, ni local) : une note. */
int
TclAnnotIsUnknown(Tcl_Interp *interp, Tcl_Obj *textObj)
{
    return TclAnnotClassify(interp, textObj, NULL, NULL, NULL) == ANN_UNKNOWN;
}

Tcl_Obj *
TclAnnotPopTop(Tcl_Obj *src, Tcl_Obj **topPtr)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(src, ir_);
    Tcl_Obj *content, *t, *n, *newN, *p2;
    Tcl_Size nn = 0, len;

    if (ir == NULL) {
	return NULL;
    }
    content = ir->v;
    TclAnnotViewTN(ir, &t, &n);
    if (n != NULL) {
	Tcl_ListObjLength(NULL, n, &nn);
    }
    if (nn > 0 && FreshStart(n) >= nn) {
	/* v16m : rien en attente dans N (expiré) ; 6 décembre : le texte
	 * brut d'un mot à sections ({/v{ }n}x) reste en attente, au-dessus
	 * de ses notes (des données) */
	if (t != NULL && !TclAnnotIsTypeRef(t)) {
	    Tcl_GetStringFromObj(t, &len);
	    if (len > 0) {
		*topPtr = t;
		return TclAnnotMake(Tcl_DuplicateObj(content),
			TclAnnotStateObj(NULL, Tcl_DuplicateObj(n)));
	    }
	}
	return NULL;
    }
    if (nn > 0) {
	Tcl_ListObjIndex(NULL, n, nn - 1, topPtr);
	newN = Tcl_DuplicateObj(n);
	Tcl_ListObjReplace(NULL, newN, nn - 1, 1, 0, NULL);
	p2 = TclAnnotStateObj(t, newN);
	if (p2 == NULL) {
	    TclDiscard(newN);
	    return Tcl_DuplicateObj(content);
	}
	if (p2 == t) {
	    TclDiscard(newN);
	}
	return TclAnnotMake(Tcl_DuplicateObj(content), p2);
    }
    if (t != NULL && !TclAnnotIsTypeRef(t)) {
	Tcl_GetStringFromObj(t, &len);
	if (len > 0) {
	    *topPtr = t;
	    return Tcl_DuplicateObj(content);
	}
    }
    return NULL;
}

/*
 * v16m : res (valeur neuve d'un constructeur) + les notes EXPIRÉES de src :
 * des métadonnées, qui suivent la valeur comme elle. Rend res lui-même s'il
 * n'y a rien à porter, sinon une valeur neuve (sans référence).
 */
Tcl_Obj *
TclAnnotKeepExpired(Tcl_Obj *res, Tcl_Obj *src)
{
    TclAnnotView sir_[1], *sir = TclAnnotGetView(src, sir_);
    TclAnnotView rir_[1], *rir;
    Tcl_Obj *st, *sn, *rt = NULL, *rn = NULL, *content = res, *newN, **elv;
    Tcl_Size fs, nn;

    if (sir == NULL) {
	return res;
    }
    TclAnnotViewTN(sir, &st, &sn);
    fs = FreshStart(sn);
    if (fs <= 1) {
	return res;			/* aucune note expirée */
    }
    rir = TclAnnotGetView(res, rir_);
    if (rir != NULL) {
	content = rir->v;
	TclAnnotViewTN(rir, &rt, &rn);
	if (FreshStart(rn) > 0) {
	    return res;			/* déjà portées */
	}
    }
    Tcl_ListObjGetElements(NULL, sn, &nn, &elv);
    newN = Tcl_NewListObj(fs, elv);	/* notes expirées et la marque */
    if (rn != NULL) {
	Tcl_ListObjGetElements(NULL, rn, &nn, &elv);
	Tcl_ListObjReplace(NULL, newN, fs, 0, nn, elv);
    }
    return TclAnnotMake(Tcl_DuplicateObj(content), TclAnnotStateObj(rt, newN));
}

/* res (valeur typée fraîche, sans pile) + la pile donnée. */
Tcl_Obj *
TclAnnotWithPending(Tcl_Obj *res, Tcl_Obj *pending)
{
    return AnnotWithNotes(res, pending);
}

#define SETTLE_MAX 64

/*
 * v18h : une valeur typée reçue par un constructeur avec une annotation
 * d'un autre type. L'annotation vérifie, elle ne convertit pas : le même
 * chemin qu'un argument typé (TclTypeCastImplicit : élargissement, base
 * d'un nominal, prédicat, variante vers sa somme). Deux lectures sans
 * changement de chaîne s'y ajoutent : string (toute valeur est une chaîne),
 * et, pour une commande qui consomme une valeur (TCLA_SETTLE_VIEW : foreach,
 * lassign, lmap, dict for, dict map), la vue {list} ou {dict} d'un produit.
 * Sinon : une erreur qui renvoie à type cast.
 */
static int
ConstructorCast(Tcl_Interp *interp, Tcl_Obj *base, TclType *cur,
	TclType *target, int flags, Tcl_Obj **valPtr)
{
    int irc;

    if (!target->nominal && (strcmp(target->name, "list") == 0
	    || strcmp(target->name, "dict") == 0)
	    && cur != NULL && cur->kind == TCLT_PRODUCT) {
	/* la vue {list} ou {dict} d'un produit : une option des commandes
	 * qui consomment une valeur (foreach, lassign, dict for...) */
	irc = (flags & TCLA_SETTLE_VIEW)
		? TclTypeCast(interp, base, target, valPtr) : TCL_CONTINUE;
    } else {
	irc = TclTypeCastAnnot(interp, base, target, valPtr);
    }
    if (irc == TCL_CONTINUE) {
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "type mismatch: the value is %s, the annotation says %s "
		    "(an annotation does not convert: use type cast %s)",
		    cur->name, target->name, target->name));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "MISMATCH",
		    (char *) NULL);
	}
	irc = TCL_ERROR;
    }
    return irc;
}

/*
 * 6 décembre : le texte brut d'un mot écrit avec une section ({X{}}5,
 * {X{ }n}5) est un type explicite : sa liste de notes porte la marque des
 * données (TclNewRawAnnotation), ce qu'un {X}5 ordinaire n'a pas.
 */
static int
RawExplicit(Tcl_Obj *t, Tcl_Obj *n)
{
    Tcl_Size l;

    if (t == NULL || TclAnnotIsTypeRef(t) || n == NULL) {
	return 0;
    }
    (void) Tcl_GetStringFromObj(t, &l);
    return l > 0 && FreshStart(n) > 0;
}

/* Le message d'un texte d'annotation mal formé (ANN_BAD). */
static void
SettleBadMessage(Tcl_Interp *interp, Tcl_Obj *textObj)
{
    Tcl_Size bl, at;
    const char *bt = Tcl_GetStringFromObj(textObj, &bl);

    if ((at = TclAnnotLegacyAt(bt, bl)) > 0) {
	TclAnnotLegacyAtError(interp, bt, bl, at);
    } else if ((at = LegacyQualified(interp, bt, bl)) > 0) {
	TclAnnotLegacyQualifiedError(interp, bt, bl, at);
    } else {
	(void) TclTypeParse(interp, bt, bl);
    }
}

static int
ExplicitUnknown(Tcl_Interp *interp, Tcl_Obj *textObj)
{
    if (interp != NULL) {
	const char *x = Tcl_GetString(textObj);

	Tcl_SetObjResult(interp, Tcl_ObjPrintf("unknown type \"%s\": "
		"{{%s}()} names a type (a note is written {(%s)})", x, x, x));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "UNKNOWN", x, (char *) NULL);
    }
    return TCL_ERROR;
}

int
TclAnnotSettle(Tcl_Interp *interp, Tcl_Obj *objPtr, const TclType *ctx,
	int flags, Tcl_Obj **resultPtr)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(objPtr, ir_);
    Tcl_Obj *content, *t, *n, *pend, **elv, *remaining, *val = NULL, *res;
    TclType *cur = NULL, *rt[SETTLE_MAX], *tp;
    int curVar = -1, rv[SETTLE_MAX], nr = 0, changed = 0, stopped = 0;
    int cls, v, variant = -1, nany = 0;
    const TclType *anyT[SETTLE_MAX];
    char keep[SETTLE_MAX * 4];
    Tcl_Size np, i, j;

    *resultPtr = objPtr;
    if (ir == NULL) {
	return TCL_OK;
    }
    content = ir->v;
    TclAnnotViewTN(ir, &t, &n);
    if (n == NULL && t != NULL && TclAnnotIsTypeRef(t) && !(flags & TCLA_SETTLE_KEEP)) {
	return TCL_OK;		/* type résolu, aucune note : rien à faire */
    }
    if (t != NULL && TclAnnotIsTypeRef(t)) {
	Tcl_ObjInternalRep *tir = Tcl_FetchInternalRep(t, &tclTypeRefObjType);

	cur = TYPEREF_IR_TP(tir);
	curVar = TYPEREF_IR_VARIANT(tir);
    } else if (t != NULL) {
	changed = 1;			/* texte brut ou marque {} : à replier */
    }
    if (flags & TCLA_SETTLE_KEEP) {
	if (cur != NULL) {
	    changed = 1;		/* set {}y $x : le type résolu part */
	}
	cur = NULL;
    }
    pend = PendingOf(objPtr, 1);
    Tcl_IncrRefCount(pend);
    Tcl_ListObjGetElements(NULL, pend, &np, &elv);
    if (np > (Tcl_Size) sizeof(keep)) {
	np = (Tcl_Size) sizeof(keep);
    }

    if (flags & TCLA_SETTLE_NOTES) {
	/*
	 * Un rangement sans type (6 décembre) : rien n'est lu comme un type.
	 * Les annotations en attente expirent tout de suite en notes, comme
	 * après une commande qui ne les consomme pas ; le type déjà résolu
	 * reste. Une étiquette {/f} reste à son constructeur (le rangement la
	 * refuse, plus bas).
	 */
	TclAnnotView cv_[1], *cv = TclAnnotGetView(objPtr, cv_);
	int cleared = 0, explicitT = 0;
	int rawX = (cv != NULL) && RawExplicit(cv->t, cv->n);

	if (cv != NULL && cv->t != NULL && !TclAnnotIsTypeRef(cv->t)) {
	    Tcl_Size tl;

	    (void) Tcl_GetStringFromObj(cv->t, &tl);
	    cleared = (tl == 0);	/* {}$x : le type retiré, les notes
					 * gardées (chemin ordinaire) */
	}
	for (i = 0; i < np && !cleared; i++) {
	    Tcl_Size ll;
	    const char *lt = Tcl_GetStringFromObj(elv[i], &ll);
	    TclType *xt;
	    int xv;

	    if (TclLabelIs(lt, ll)) {
		break;
	    }
	    /* Sans contrat, rien ne dit si {X} est un type ou une note : un
	     * type connu est ambigu ({X{}} : un type, {{}X} : une note). */
	    cls = TclAnnotClassify(interp, elv[i], NULL, &xt, &xv);
	    if (i == 0 && rawX) {
		if (cls == ANN_TYPE) {
		    explicitT = 1;	/* {X{}}5 : le type, explicite */
		    continue;
		}
		if (cls == ANN_UNKNOWN) {
		    (void) ExplicitUnknown(interp, elv[i]);
		    Tcl_DecrRefCount(pend);
		    return TCL_ERROR;
		}
	    }
	    if (cls == ANN_TYPE) {
		const char *x = Tcl_GetString(elv[i]);

		if (interp != NULL) {
		    Tcl_SetObjResult(interp, Tcl_ObjPrintf("annotation {%s} "
			    "on a value stored without a type is ambiguous: "
			    "write {{%s}()} for the type, {(%s)} for a note",
			    x, x, x));
		    Tcl_SetErrorCode(interp, "TCL", "TYPE", "AMBIGUOUS",
			    (char *) NULL);
		}
		Tcl_DecrRefCount(pend);
		return TCL_ERROR;
	    }
	    if (cls == ANN_BAD) {
		/* pas un type : une note si le texte se lit en notes
		 * ({b=1}x), sauf les formes retirées */
		Tcl_Obj *lv = NULL;

		if (TclAnnotLegacyAt(lt, ll) < 0
			&& LegacyQualified(interp, lt, ll) < 0
			&& (lv = TclAnnotNotesParse(NULL, elv[i])) != NULL) {
		    TclDiscard(lv);
		    continue;
		}
		SettleBadMessage(interp, elv[i]);
		Tcl_DecrRefCount(pend);
		return TCL_ERROR;
	    }
	}
	if (explicitT) {
	    flags &= ~TCLA_SETTLE_NOTES;	/* le chemin ordinaire le pose */
	} else if (!cleared && i == np) {
	    Tcl_DecrRefCount(pend);
	    res = Tcl_DuplicateObj(objPtr);
	    Tcl_IncrRefCount(res);
	    TclAnnotExpire(interp, res);
	    res->refCount--;
	    *resultPtr = res;
	    return TCL_OK;
	}
    }

    /* Dépilement depuis le sommet. */
    for (i = np - 1; i >= 0; i--) {
	keep[i] = 1;
	if (stopped) {
	    continue;
	}
	cls = TclAnnotClassify(interp, elv[i], ctx, &tp, &v);
	if (cls == ANN_LOCAL) {
	    if (nr > 0 && rv[nr - 1] < 0 && rt[nr - 1]->kind == TCLT_SUM
		    && (cur == NULL || cur != rt[nr - 1])) {
		/* (v16w : aussi sur une valeur typée d'un autre type, {s:}$d :
		 * sa valeur est la charge) */
		/* type cast S {/v}x (v16l) : l'étiquette sous le type d'une
		 * somme nomme sa variante. */
		Tcl_Size fi = TclAnnotLabelIndex(rt[nr - 1],
			Tcl_GetString(elv[i]));

		if (fi >= 0 && SettleLabelChain(interp, &rt[nr - 1],
			elv[i]) != TCL_OK) {
		    Tcl_DecrRefCount(pend);
		    return TCL_ERROR;
		}
		if (fi >= 0) {
		    rv[nr - 1] = (int) fi;
		    keep[i] = 0;	/* consommée */
		    changed = 1;
		    continue;
		}
	    }
	    {
		Tcl_Size ll;
		const char *lt = Tcl_GetStringFromObj(elv[i], &ll);

		if (TclLabelIs(lt, ll)) {
		    /* {/nom} (v16l) : une étiquette reste en attente pour le
		     * constructeur qui la lira (champ, variante, chemin) ; un
		     * rangement final la refuse (TclAnnotLabelOf). */
		    stopped = 1;
		    continue;
		}
	    }
	    keep[i] = 0;		/* éphémère : jamais rangée */
	    changed = 1;
	    continue;
	}
	if (flags & TCLA_SETTLE_KEEP) {
	    continue;			/* rien n'est résolu */
	}
	if (flags & TCLA_SETTLE_NOTES) {
	    continue;			/* un rangement sans type : des notes */
	}
	if (cls == ANN_UNKNOWN && i == 0 && RawExplicit(t, n)) {
	    (void) ExplicitUnknown(interp, elv[i]);	/* {X{}} : un type */
	    Tcl_DecrRefCount(pend);
	    return TCL_ERROR;
	}
	if (cls == ANN_TYPE && nr > 0 && rv[nr - 1] < 0
		&& rt[nr - 1]->kind == TCLT_SUM && cur == NULL) {
	    /* 12 décembre : {v} sous une somme nomme d'abord sa variante,
	     * avant un type global du même nom (erreur s'ils diffèrent) */
	    Tcl_Size fi;

	    if (TclAnnotBareMember(interp, rt[nr - 1],
		    Tcl_GetString(elv[i]), &fi) != TCL_OK) {
		Tcl_DecrRefCount(pend);
		return TCL_ERROR;
	    }
	    if (fi >= 0) {
		rv[nr - 1] = (int) fi;
		keep[i] = 0;
		changed = 1;
		stopped = 1;
		continue;
	    }
	}
	if (cls == ANN_TYPE && nr < SETTLE_MAX) {
	    rt[nr] = tp;
	    rv[nr] = v;
	    nr++;
	    keep[i] = 0;
	    changed = 1;
	    continue;
	}
	if (cls == ANN_BAD && !(flags & TCLA_SETTLE_CAST)) {
	    /* 6 décembre : pas un type, mais des notes lisibles ({b=1}x) :
	     * une note (sauf les formes retirées) */
	    Tcl_Size ll;
	    const char *lt = Tcl_GetStringFromObj(elv[i], &ll);
	    Tcl_Obj *lv = NULL;

	    if (TclAnnotLegacyAt(lt, ll) < 0
		    && LegacyQualified(interp, lt, ll) < 0
		    && (lv = TclAnnotNotesParse(NULL, elv[i])) != NULL) {
		TclDiscard(lv);
		stopped = 1;
		continue;
	    }
	}
	if (cls == ANN_BAD) {
	    Tcl_Size bl;
	    const char *bt = Tcl_GetStringFromObj(elv[i], &bl);

	    {
		(void) bt;
		(void) bl;
		SettleBadMessage(interp, elv[i]);
	    }					/* le message d'erreur */
	    Tcl_DecrRefCount(pend);
	    return TCL_ERROR;
	}
	if (nr > 0 && rv[nr - 1] < 0 && rt[nr - 1]->kind == TCLT_SUM
		&& cur == NULL) {
	    /* type cast S {v}x : la balise sous le type d'une somme nomme
	     * sa variante (comme set {S}y {v}x). */
	    Tcl_Size fi = TclAnnotLabelIndex(rt[nr - 1],
		    Tcl_GetString(elv[i]));	/* {/v} (v16l) */

	    if (fi < 0) {
		/* 12 décembre : {v}, le nom de la variante */
		if (TclAnnotBareMember(interp, rt[nr - 1],
			Tcl_GetString(elv[i]), &fi) != TCL_OK) {
		    Tcl_DecrRefCount(pend);
		    return TCL_ERROR;
		}
		if (fi >= 0) {
		    rv[nr - 1] = (int) fi;
		    keep[i] = 0;
		    changed = 1;
		    stopped = 1;
		    continue;
		}
	    }
	    if (fi >= 0 && SettleLabelChain(interp, &rt[nr - 1], elv[i])
		    != TCL_OK) {
		Tcl_DecrRefCount(pend);
		return TCL_ERROR;
	    }
	    if (fi >= 0) {
		rv[nr - 1] = (int) fi;
		keep[i] = 0;
		changed = 1;
		stopped = 1;
		continue;
	    }
	}
	if (cls == ANN_UNKNOWN && interp != NULL
		&& (flags & TCLA_SETTLE_DATA)
		&& !(flags & TCLA_SETTLE_CAST)) {	/* 13 déc. : une donnée */
	    /*
	     * v18h : dans un constructeur, une annotation sur la valeur est
	     * un type connu. Un nom inconnu n'y devient plus une note : son
	     * sens dépendrait de ce qui est déclaré au moment où la commande
	     * s'exécute. Restent permises : la note d'instrument {@nom}, et
	     * l'étiquette qualifiée {P/f} (lue par le constructeur de P).
	     */
	    Tcl_Size ul;
	    const char *ut = Tcl_GetStringFromObj(elv[i], &ul);

	    Tcl_Size mi = -1, q;
	    int plain = (ul > 0);

	    for (q = 0; q < ul; q++) {
		if (!(isalnum(UCHAR(ut[q])) || ut[q] == '_' || ut[q] == ':'
			|| (ut[q] & 0x80)) || (ut[q] == ':' && q == ul - 1)) {
		    plain = 0;	/* {x:}, {b=1} : refusés plus loin */
		}
	    }
	    if (plain && ctx != NULL) {
		(void) TclAnnotBareMember(NULL, ctx, ut, &mi);
	    }
	    if (plain && mi < 0 && !(ul > 1 && ut[0] == '@')
		    && memchr(ut, '/', ul) == NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf("unknown type \"%s\" "
			"(a note is written {(%s)})", ut, ut));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "UNKNOWN", ut,
			(char *) NULL);
		Tcl_DecrRefCount(pend);
		return TCL_ERROR;
	    }
	}
	stopped = 1;			/* nom inconnu, ou variante de ctx */
    }

    if (!changed) {
	Tcl_DecrRefCount(pend);
	return TCL_OK;			/* rien à faire : la valeur telle quelle */
    }

    /*
     * v17e : any et les méta-types ne convertissent rien : ils sortent de
     * la pile des types, et l'état de la valeur obtenue est vérifié à la
     * fin ({typed}$x, proc f {{bare}a}).
     */
    for (i = 0, j = 0; i < nr; i++) {
	if (TclTypeIsAny(rt[i])) {
	    if (nany < SETTLE_MAX) {
		anyT[nany++] = rt[i];
	    }
	} else {
	    rt[j] = rt[i];
	    rv[j] = rv[i];
	    j++;
	}
    }
    nr = (int) j;

    /*
     * 12 décembre : {S}{S/v}x, la plus récente plus large : une variante de
     * la somme la plus récente la restreint (return {S/v}$x dans une
     * procédure {S}, comme return {/v}$x).
     */
    for (j = 1; j < nr; j++) {
	if (TclTypeIsVariant(rt[j]) && rt[j]->variantOf == rt[0]
		&& rv[0] < 0) {
	    Tcl_Size k;

	    rt[0] = rt[j];
	    rv[0] = (int) rt[j]->variantIdx;
	    for (k = j; k + 1 < nr; k++) {
		rt[k] = rt[k + 1];
		rv[k] = rv[k + 1];
	    }
	    nr--;
	    j--;
	}
    }

    /* Cohérence : la plus récente doit entrer dans chacune des autres. */
    for (j = 1; j < nr; j++) {
	if (!TclTypeEnters(rt[j], rt[0])) {
	    if (interp != NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"contradictory annotations %s and %s",
			rt[0]->name, rt[j]->name));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "CONTRADICT",
			(char *) NULL);
	    }
	    Tcl_DecrRefCount(pend);
	    return TCL_ERROR;
	}
    }

    /* Le cast. */
    if (nr > 0 && cur != NULL && cur == rt[0] && cur->kind == TCLT_SUM
	    && rv[0] >= 0 && curVar >= 0 && rv[0] != curVar) {
	/* {S/b}$v, v en S/a : d'une variante à l'autre (règle, ou cast). */
	Tcl_Obj *c, *pl = content;

	if (TclSumTagged(cur)) {	/* v16w : la charge de "v charge" */
	    TclSumDecode(cur, content, &pl);
	    if (pl == NULL) {
		pl = content;
	    }
	}
	if (!(flags & TCLA_SETTLE_CAST)) {
	    /* v18h : un constructeur ne convertit pas d'une variante à
	     * l'autre : type cast */
	    if (interp != NULL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf("type mismatch: the "
			"value is %s/%s, the annotation says %s/%s (an "
			"annotation does not convert: use type cast)",
			cur->name, Tcl_GetString(cur->fields[curVar].name), rt[0]->name,
			Tcl_GetString(rt[0]->fields[rv[0]].name)));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "MISMATCH", (char *) NULL);
	    }
	    Tcl_DecrRefCount(pend);
	    return TCL_ERROR;
	}
	if (TclTypeVariantConvert(interp, cur, curVar, pl, rv[0], &c)
		!= TCL_OK) {
	    Tcl_DecrRefCount(pend);
	    return TCL_ERROR;
	}
	if (TclSumTagged(cur)) {
	    Tcl_Obj *w = TclSumMake(cur, rv[0], c);

	    TclDiscard(c);
	    c = w;
	}
	val = TclNewAnnotated(interp, cur, rv[0], c);
	TclDiscard(c);
	Tcl_IncrRefCount(val);
    } else if (nr > 0 && cur != NULL && cur != rt[0]
	    && rt[0]->kind == TCLT_SUM && rv[0] >= 0) {
	/* v16w : {const:}$d, d typée (string) : l'étiquette nomme la
	 * variante, la valeur de d est sa charge */
	Tcl_Obj *copy;
	TclType *pt = rv[0] < rt[0]->nfields ? rt[0]->fields[rv[0]].type
		: NULL;

	if (pt != NULL && pt->kind == TCLT_SUM && curVar >= 0
		&& TclTypeSumRoot(cur) == TclTypeSumRoot(pt)) {
	    /* v18b : {/some}$t, t une valeur de la somme qu'est la charge :
	     * la charge garde son type et sa variante (mesure/some/celsius) */
	    copy = TclAnnotMake(Tcl_DuplicateObj(content),
		    TclAnnotTypeRefObj(interp, pt, curVar));
	} else {
	    copy = Tcl_DuplicateObj(content);
	}

	Tcl_IncrRefCount(copy);
	if (TclTypeComplete(interp, rt[0], copy, rv[0], &variant) != TCL_OK) {
	    Tcl_DecrRefCount(copy);
	    Tcl_DecrRefCount(pend);
	    return TCL_ERROR;
	}
	val = TclNewAnnotated(interp, rt[0], variant, copy);
	Tcl_IncrRefCount(val);
	Tcl_DecrRefCount(copy);
    } else if (nr > 0 && cur != NULL) {
	Tcl_Obj *base = TclAnnotMake(Tcl_DuplicateObj(content),
		TclAnnotTypeRefObj(interp, cur, curVar));

	Tcl_IncrRefCount(base);
	if (((flags & TCLA_SETTLE_CAST)
		? TclTypeCast(interp, base, rt[0], &val)
		: ConstructorCast(interp, base, cur, rt[0], flags, &val))
		!= TCL_OK) {
	    Tcl_DecrRefCount(base);
	    Tcl_DecrRefCount(pend);
	    return TCL_ERROR;
	}
	if (val == base) {
	    val = TclAnnotMake(Tcl_DuplicateObj(content),
		    TclAnnotTypeRefObj(interp, cur, curVar));
	}
	Tcl_IncrRefCount(val);
	Tcl_DecrRefCount(base);
    } else if (nr > 0) {
	Tcl_Obj *copy = Tcl_DuplicateObj(content);

	Tcl_IncrRefCount(copy);
	if (TclTypeCompleteBare(interp, rt[0], copy, rv[0], &variant) != TCL_OK) {
	    Tcl_DecrRefCount(copy);
	    Tcl_DecrRefCount(pend);
	    return TCL_ERROR;
	}
	val = TclNewAnnotated(interp, rt[0], variant, copy);
	Tcl_IncrRefCount(val);
	Tcl_DecrRefCount(copy);
    } else if (cur != NULL) {
	val = TclAnnotMake(Tcl_DuplicateObj(content),
		TclAnnotTypeRefObj(interp, cur, curVar));
	Tcl_IncrRefCount(val);
    }

    /* La pile restante, dans l'ordre : d'abord les notes expirées (v16m),
     * marque comprise, telles quelles. */
    remaining = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(remaining);
    if (n != NULL) {
	Tcl_Size fs = FreshStart(n);

	if (fs > 0) {
	    Tcl_Obj **xv;
	    Tcl_Size xn;

	    Tcl_ListObjGetElements(NULL, n, &xn, &xv);
	    Tcl_ListObjReplace(NULL, remaining, 0, 0, fs, xv);
	}
    }
    for (i = 0; i < np; i++) {
	if (keep[i]) {
	    Tcl_ListObjAppendElement(NULL, remaining, elv[i]);
	}
    }
    Tcl_ListObjLength(NULL, remaining, &np);
    if (val != NULL) {
	TclAnnotView vir_[1], *vir = TclAnnotGetView(val, vir_);

	res = (np == 0) ? val : TclAnnotMake(
		vir->v,
		TclAnnotStateObj(vir->t, remaining));
	if (res != val) {
	    Tcl_IncrRefCount(res);
	    Tcl_DecrRefCount(val);
	}
	/* res tient une référence ; on la rend « sans référence propre » en
	 * la confiant au résultat (l'appelant l'incrémente). */
	res->refCount--;
    } else if (np > 0) {
	res = TclAnnotMake(Tcl_DuplicateObj(content), TclAnnotStateObj(NULL,
		remaining));
    } else {
	res = Tcl_DuplicateObj(content);	/* plus rien : valeur ordinaire */
    }
    Tcl_DecrRefCount(remaining);
    Tcl_DecrRefCount(pend);
    for (i = 0; i < nany; i++) {
	if (TclTypeMetaCheck(interp, anyT[i], res) != TCL_OK) {
	    TclDiscard(res);
	    return TCL_ERROR;
	}
    }
    *resultPtr = res;
    return TCL_OK;
}

/* --------------------------------------------------------------------
 * Intégration au noyau : mots annotés {type}mot
 * -------------------------------------------------------------------- */

/* Un des mots de la commande analysée est-il annoté ({type}mot) ? Sert à
 * TclCompileSetCmd, qui laisse alors le travail à l'exécution. */
int
TclHasAnnotatedWord(Tcl_Parse *parsePtr)
{
    Tcl_Token *tokenPtr = parsePtr->tokenPtr;
    Tcl_Size i;

    for (i = 0; i < parsePtr->numWords; i++) {
	if (tokenPtr->type == TCL_TOKEN_WORD && tokenPtr->numComponents > 0
		&& tokenPtr[1].type == TCL_TOKEN_ANNOT) {
	    return 1;
	}
	tokenPtr += tokenPtr->numComponents + 1;
    }
    return 0;
}

/* Le mot (TCL_TOKEN_WORD) est-il de la forme {texte}mot où texte est une annotation
 * LOCALE (un caractère que la grammaire des types refuse) ? Renvoie son texte (objet
 * à libérer par l'appelant) ou NULL. Sert à TclCompileSetCmd. */
Tcl_Obj *
TclAnnotLocalWordText(Tcl_Interp *interp, Tcl_Token *wordTokenPtr)
{
    Tcl_Obj *saved, *text;
    int local;

    if (wordTokenPtr->type != TCL_TOKEN_WORD || wordTokenPtr->numComponents < 1
	    || wordTokenPtr[1].type != TCL_TOKEN_ANNOT
	    || wordTokenPtr[1].numComponents > 0) {	/* "X"word : dynamique */
	return NULL;
    }
    saved = Tcl_GetObjResult(interp);
    Tcl_IncrRefCount(saved);
    text = Tcl_NewStringObj(wordTokenPtr[1].start, wordTokenPtr[1].size);
    Tcl_IncrRefCount(text);
    {
	Tcl_Size hs, hl;
	Tcl_Obj *sn = NULL;

	/* une tête suivie de notes ({{T}(n)}) n'est pas locale */
	local = TclAnnotSections(NULL, wordTokenPtr[1].start,
		wordTokenPtr[1].size, &hs, &hl, &sn) == 0;
	TclDiscard(sn);
    }
    local = local && TclAnnotLegacyAt(wordTokenPtr[1].start,
	    wordTokenPtr[1].size) < 0
	    && (TclTypeParse(interp, wordTokenPtr[1].start,
		    wordTokenPtr[1].size) == NULL) && RawIsLocal(interp);
					/* v17f : {T@notes} n'est pas local */
    Tcl_SetObjResult(interp, saved);
    Tcl_DecrRefCount(saved);
    if (!local) {
	Tcl_DecrRefCount(text);
	return NULL;
    }
    return text;		/* refCount 1 : à libérer */
}

/* ::tcl::annotlocal text : émis par TclCompileSetCmd pour « set x {-v}mot » :
 * une annotation locale ne s'adresse qu'à l'appelé, pas à une variable. */
static int
AnnotLocalObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    (void) clientData;
    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "text");
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
	    "local annotation {%s} cannot be stored by \"set\": it only "
	    "applies between a caller and the command it calls",
	    Tcl_GetString(objv[1])));
    Tcl_SetErrorCode(interp, "TCL", "TYPE", "LOCALANNOT", (char *)NULL);
    return TCL_ERROR;
}

/* --------------------------------------------------------------------
 * Annotations en attente et expiration IMMÉDIATE
 * --------------------------------------------------------------------
 *
 * Une annotation en attente (un type non résolu, une note pas encore
 * donnée) peut être changée en note sur place par TclAnnotExpire, au moment
 * où un receveur décide qu'elle n'est plus pour lui (rangement, retour). Il
 * n'y a plus d'expiration différée à la fin d'une commande (10 décembre,
 * TIP 1 § 3.8) : un mot écrit est une enveloppe de mot, que la substitution
 * défait et que le verbe lit ; aucune inscription, aucune marque.
 */

/* L'objet a-t-il une annotation encore en attente (texte brut, note) ? */
static int
HasFresh(Tcl_Obj *objPtr, Tcl_Obj **tPtr, Tcl_Obj **nPtr)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(objPtr, ir_);
    Tcl_Obj *t, *n;
    Tcl_Size len, nn = 0;

    if (ir == NULL) {
	return 0;
    }
    TclAnnotViewTN(ir, &t, &n);
    *tPtr = t;
    *nPtr = n;
    if (t != NULL && !TclAnnotIsTypeRef(t)) {
	Tcl_GetStringFromObj(t, &len);
	if (len > 0) {
	    return 1;
	}
    }
    if (n != NULL) {
	Tcl_ListObjLength(NULL, n, &nn);
    }
    return FreshStart(n) < nn;
}

/* Une étiquette {nom:} ou une annotation locale : ne survit pas. */
static int
IsEphemeral(Tcl_Interp *interp, Tcl_Obj *text)
{
    Tcl_Size l;
    const char *s = Tcl_GetStringFromObj(text, &l);

    if (TclLabelIs(s, l)) {
	return 1;
    }
    return interp != NULL
	    && TclAnnotClassify(interp, text, NULL, NULL, NULL) == ANN_LOCAL;
}

/*
 * L'état (ptr2) est changé EN PLACE, pas seulement l'objet : les copies de la
 * valeur (Tcl_DuplicateObj, que concat ou lindex peuvent faire) partagent cet
 * état et expirent avec elle. L'état est un texte brut ({int}5) ou un objet
 * annotstate {T, N} ; jamais une référence de type (rien en attente).
 */
static void
SetStateInPlace(Tcl_Obj *st, Tcl_Obj *newT, Tcl_Obj *newN)
{
    Tcl_ObjInternalRep ir;

    if (newT != NULL) {
	Tcl_IncrRefCount(newT);
    }
    Tcl_IncrRefCount(newN);
    if (st->typePtr == &tclAnnotStateObjType) {
	Tcl_Obj *ot = ANNOTSTATE_T(st);
	Tcl_Obj *on = ANNOTSTATE_N(st);

	ANNOTSTATE_IR_SET(&st->internalRep, newT, newN);
	if (ot != NULL) {
	    Tcl_DecrRefCount(ot);
	}
	if (on != NULL) {
	    Tcl_DecrRefCount(on);
	}
    } else {
	(void) Tcl_GetString(st);
	TclFreeInternalRep(st);
	ANNOTSTATE_IR_SET(&ir, newT, newN);
	Tcl_StoreInternalRep(st, &tclAnnotStateObjType, &ir);
    }
    TclInvalidateStringRep(st);
}

static void AnnotExpireEx(Tcl_Interp *interp, Tcl_Obj *objPtr,
	int keepLabels);

void
TclAnnotExpire(Tcl_Interp *interp, Tcl_Obj *objPtr)
{
    AnnotExpireEx(interp, objPtr, 0);
}

/*
 * v18h : la liaison d'un paramètre non typé : l'annotation écrite sur le mot
 * expire tout de suite (une option, que la procédure lit) ; une étiquette
 * {/x} y reste lisible comme note au lieu d'être jetée.
 */
void
TclAnnotExpireArg(Tcl_Interp *interp, Tcl_Obj *objPtr)
{
    AnnotExpireEx(interp, objPtr, 1);
}

static int
DropOnExpire(Tcl_Interp *interp, Tcl_Obj *text, int keepLabels)
{
    if (keepLabels) {
	Tcl_Size l;
	const char *s = Tcl_GetStringFromObj(text, &l);

	if (TclLabelIs(s, l)) {
	    return 0;
	}
    }
    return IsEphemeral(interp, text);
}

/*
 * v18j : une annotation qui devient une note : si son texte se lit comme
 * plusieurs notes (a,b ; style.(gras,couleur=x)), elle est rangée feuille
 * par feuille, comme note set ; sinon (un type, int@a, un texte quelconque)
 * telle quelle. Rend le nombre de notes ajoutées.
 */
static int
NoteAppendSplit(Tcl_Obj *newN, Tcl_Obj *text)
{
    const char *s = Tcl_GetString(text);
    Tcl_Obj *leaves, **lv;
    Tcl_Size n = 0, i;

    if (TclAnnotLegacyAt(s, (Tcl_Size) strlen(s)) < 0
	    && (strchr(s, ',') != NULL || strchr(s, '(') != NULL)) {
	leaves = TclAnnotNotesParse(NULL, text);
	if (leaves != NULL) {
	    Tcl_IncrRefCount(leaves);
	    Tcl_ListObjGetElements(NULL, leaves, &n, &lv);
	    for (i = 0; i < n; i++) {
		Tcl_ListObjAppendElement(NULL, newN, TclAnnotNoteLeafText(lv[i]));
	    }
	    Tcl_DecrRefCount(leaves);
	    if (n > 0) {
		return (int) n;
	    }
	}
    }
    Tcl_ListObjAppendElement(NULL, newN, Tcl_DuplicateObj(text));
    return 1;
}

static void
AnnotExpireEx(Tcl_Interp *interp, Tcl_Obj *objPtr, int keepLabels)
{
    Tcl_ObjInternalRep *ir;
    Tcl_Obj *t, *n, *newN, **elv, *newT, *st;
    Tcl_Size nn = 0, fs, i, len, kept = 0;
    Tcl_InterpState state = NULL;

    if (!HasFresh(objPtr, &t, &n)
	    || objPtr->typePtr != &tclAnnotatedObjType) {
	return;
    }
    if (interp != NULL) {
	state = Tcl_SaveInterpState(interp, TCL_OK);
    }
    ir = Tcl_FetchInternalRep(objPtr, &tclAnnotatedObjType);	/* écriture */
    st = TCL_ANNOT_IR_S(ir);
    /* l'état de CETTE enveloppe (sur Annot(Typé(V)), son T est NULL : le
     * type est celui de l'enveloppe intérieure, qui n'expire pas) */
    TclAnnotSplitT(st, &t, &n);
    Tcl_IncrRefCount(st);
    newN = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(newN);
    fs = FreshStart(n);
    if (n != NULL) {
	Tcl_ListObjGetElements(NULL, n, &nn, &elv);
	if (fs > 0) {
	    Tcl_ListObjReplace(NULL, newN, 0, 0, fs - 1, elv);
	    kept = fs - 1;
	}
    }
    newT = t;
    if (t != NULL && !TclAnnotIsTypeRef(t)) {
	Tcl_GetStringFromObj(t, &len);
	if (len > 0) {
	    newT = NULL;		/* {int}5 brut : devient une note */
	    if (!DropOnExpire(interp, t, keepLabels)) {
		kept += NoteAppendSplit(newN, t);
	    }
	}
    }
    if (n != NULL) {
	Tcl_ListObjGetElements(NULL, n, &nn, &elv);
	for (i = fs; i < nn; i++) {
	    if (!DropOnExpire(interp, elv[i], keepLabels)) {
		/* une note déjà dans la pile (annotate, texte relu) : telle
		 * quelle ; seul le texte écrit sur le mot se découpe */
		Tcl_ListObjAppendElement(NULL, newN, elv[i]);
		kept++;
	    }
	}
    }
    if (state != NULL) {
	Tcl_RestoreInterpState(interp, state);
    }
    if (newT != NULL) {
	Tcl_IncrRefCount(newT);		/* survit au changement de st */
    }
    Tcl_ListObjAppendElement(NULL, newN, Tcl_NewObj());	/* la marque */
    SetStateInPlace(st, newT, newN);
    Tcl_DecrRefCount(newN);
    if (kept == 0) {
	/* Plus rien d'écrit sur cet objet : il redevient une valeur
	 * ordinaire (sa chaîne), ou garde son seul type résolu. Ses copies
	 * gardent l'état marqué, sans note. */
	Tcl_Obj *inner = TCL_ANNOT_IR_V(ir);

	if (inner->typePtr == &tclTypedObjType
		&& (newT == NULL || TclAnnotIsTypeRef(newT))) {
	    /* Annot(Typé(V)) : il redevient Typé(V), sur place. V n'est
	     * jamais partagé entre deux enveloppes : copié si l'intérieure
	     * a d'autres détenteurs. */
	    Tcl_Obj *iv = TCL_ANNOT_V(inner), *it = TCL_ANNOT_S(inner);
	    Tcl_ObjInternalRep nir;

	    iv = (inner->refCount > 1) ? Tcl_DuplicateObj(iv) : iv;
	    Tcl_IncrRefCount(iv);
	    Tcl_IncrRefCount(it);
	    (void) Tcl_GetString(objPtr);
	    TCL_ANNOT_IR_SET(&nir, iv, it);
	    Tcl_StoreInternalRep(objPtr, &tclTypedObjType, &nir);
	} else if (newT == NULL) {
	    (void) Tcl_GetString(objPtr);
	    TclFreeInternalRep(objPtr);
	} else {
	    TCL_ANNOT_IR_SETS(ir, newT);
	    Tcl_IncrRefCount(newT);
	    Tcl_DecrRefCount(st);
	    if (TclAnnotIsTypeRef(newT)) {
		objPtr->typePtr = &tclTypedObjType;	/* même disposition */
	    }
	}
    }
    if (newT != NULL) {
	Tcl_DecrRefCount(newT);
    }
    Tcl_DecrRefCount(st);
}

int
TclAnnotHasFresh(Tcl_Obj *objPtr)
{
    Tcl_Obj *t, *n;

    return HasFresh(objPtr, &t, &n);
}

/*
 * v16m : un argument de VALEUR d'une commande qui le consomme (foreach,
 * lmap, dict for, dict map, lassign) : la commande reçoit le mot, elle résout
 * son annotation en attente ({list}$p, {dict}$p, {int}$x), comme un
 * constructeur sans contexte. *resPtr reçoit une référence possédée.
 */
/*
 * 13 décembre : un mot rangé comme DONNÉE (une variable, un élément d'une
 * liste typée) admet une tête de type, une étiquette {/v}, une note
 * d'instrument {@nom}, ou aucune ; une préposition ({~}, {-v}) y est une
 * erreur (un nom inconnu aussi, refusé plus loin avec son message). (Une liste non typée reste ambivalente : elle
 * construit aussi des appels, et garde leurs têtes.) Les notes {(…)} ne
 * sont pas des têtes.
 */
int
TclAnnotCheckDataWord(Tcl_Interp *interp, Tcl_Obj *w)
{
    Tcl_Obj *head;
    const char *h;
    Tcl_Size hl, k = 0;
    int cls, plain = 1;

    if (w == NULL || !TCL_WORD_P(w)) {
	return TCL_OK;
    }
    head = TCL_WORD_HEAD(w);
    h = Tcl_GetStringFromObj(head, &hl);
    if (hl == 0 || h[0] == '@' || TclLabelIs(h, hl)) {
	return TCL_OK;
    }
    cls = TclAnnotClassify(interp, head, NULL, NULL, NULL);
    if (cls != ANN_LOCAL) {
	/* un type, ou un texte que la suite refuse avec son propre message
	 * (nom inconnu, étiquette qualifiée, variante inconnue…) */
	(void) plain;
	(void) k;
	return TCL_OK;
    }
    if (interp == NULL) {
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
	    "annotation {%s} is not a type: a stored value takes a type, "
	    "a label {/v} or notes {(…)}", h));
    Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "ANNOTATION", h,
	    (char *) NULL);
    return TCL_ERROR;
}

int
TclAnnotSettleValueArg(Tcl_Interp *interp, Tcl_Obj *objPtr,
	Tcl_Obj **resPtr)
{
    Tcl_Obj *t, *n, *res = NULL;

    if (TclAnnotCheckDataWord(interp, objPtr) != TCL_OK) {
	return TCL_ERROR;		/* lappend L {~}x sous contrat */
    }

    if (!HasFresh(objPtr, &t, &n)) {
	Tcl_IncrRefCount(objPtr);
	*resPtr = objPtr;
	return TCL_OK;
    }
    if (TclAnnotSettle(interp, objPtr, NULL, TCLA_SETTLE_VIEW
	    | TCLA_SETTLE_DATA, &res) != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(res);
    *resPtr = res;
    return TCL_OK;
}

/*
 * v16m : {T}mot reçu par une boucle compilée (foreach, lmap, dict for, dict
 * map) : la boucle le résout tout de suite, sans fabriquer la valeur annotée
 * intermédiaire (instruction annotCast). Même résultat que
 * TclAnnotSettleValueArg sur [::tcl::annotate T valeur]. Rend une valeur
 * sans référence propre (la valeur elle-même si rien ne change).
 */
int
TclAnnotCastText(Tcl_Interp *interp, Tcl_Obj *typeText, Tcl_Obj *value,
	Tcl_Obj **resultPtr)
{
    TclType *tp = NULL, *cur = NULL;
    int v = -1, cls, curVar = -1, variant = -1;
    Tcl_Obj *res = NULL, *ann = NULL;

    if (TclIsAnnotated(value) && !TclAnnotIsSettled(value)) {
	goto general;			/* la valeur a déjà des notes */
    }
    if (strstr(Tcl_GetString(typeText), "=$") != NULL
	    || strstr(Tcl_GetString(typeText), "=[") != NULL) {
	goto general;			/* v18j : TclAnnotateValue substitue */
    }
    cls = TclAnnotClassify(interp, typeText, NULL, &tp, &v);
    if (cls == ANN_BAD) {
	Tcl_Size bl;
	const char *bt = Tcl_GetStringFromObj(typeText, &bl);

	(void) TclTypeParse(interp, bt, bl);	/* le message */
	return TCL_ERROR;
    }
    if (cls != ANN_TYPE) {
	if (Tcl_GetString(typeText)[0] == '\0') {
	    goto general;		/* {} : retirer le type */
	}
	if (cls == ANN_UNKNOWN) {
	    goto general;		/* v18h : le réglage dit l'erreur */
	}
	*resultPtr = value;		/* une locale : rien à faire */
	return TCL_OK;
    }
    if (!TclIsAnnotated(value)) {
	Tcl_Obj *copy = Tcl_DuplicateObj(value);

	Tcl_IncrRefCount(copy);
	if (TclTypeCompleteBare(interp, tp, copy, v, &variant) != TCL_OK) {
	    Tcl_DecrRefCount(copy);
	    return TCL_ERROR;
	}
	res = TclNewAnnotated(interp, tp, variant, copy);
	Tcl_DecrRefCount(copy);
	*resultPtr = res;
	return TCL_OK;
    }
    (void) TclAnnotInfo(value, NULL, &cur, &curVar, NULL);
    if (cur == tp && (v < 0 || v == curVar)) {
	*resultPtr = value;
	return TCL_OK;
    }
    if (cur == tp) {
	goto general;			/* d'une variante à l'autre */
    }
    if (ConstructorCast(interp, value, cur, tp, TCLA_SETTLE_VIEW, &res)
	    != TCL_OK) {			/* v18h : ni règle, ni famille */
	return TCL_ERROR;
    }
    *resultPtr = res;
    return TCL_OK;

  general:
    if (TclAnnotateValue(interp, typeText, value, &ann) != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(ann);
    if (TclAnnotSettle(interp, ann, NULL, TCLA_SETTLE_VIEW, &res) != TCL_OK) {
	Tcl_DecrRefCount(ann);
	return TCL_ERROR;
    }
    if (res == ann) {
	ann->refCount--;		/* rendue sans référence propre */
    } else {
	Tcl_IncrRefCount(res);
	Tcl_DecrRefCount(ann);
	res->refCount--;
    }
    *resultPtr = res;
    return TCL_OK;
}

/*
 * v16x : sorti par TCL_RETURN dans une procédure typée (return {/v}$x sous
 * eval, uplevel, switch -matchvar), un résultat étiqueté est rendu dans le
 * type de retour de la procédure, comme le ferait son corps compilé. Rend le
 * code (TCL_ERROR si le résultat n'entre pas dans le type de retour).
 * (10 décembre : plus d'expiration ; ne reste que ce retour.)
 */
int
TclAnnotReturnLabel(Tcl_Interp *interp, int code)
{
    Interp *iPtr = (Interp *) interp;
    Tcl_Obj *res, *lab;

    if (code == TCL_RETURN && iPtr->framePtr != NULL
	    && iPtr->framePtr->procPtr != NULL
	    && iPtr->framePtr->procPtr->typedSig != NULL
	    && iPtr->returnLevel == 1 && iPtr->returnCode == TCL_OK) {
	res = Tcl_GetObjResult(interp);
	if (TclIsAnnotated(res)
		&& ((lab = TclAnnotLabelOf(res)) != NULL
		|| TclAnnotHasOldLabel(res))) {
	    if (lab != NULL) {
		Tcl_DecrRefCount(lab);
	    }
	    code = TclTypedProcReturn(interp, iPtr->framePtr->procPtr->typedSig,
		    code);
	}
    }
    return code;
}

/* ::tcl::annotate type value : l'équivalent exécutable de {type}valeur,
 * appelé par le code compilé et par TclSubstTokens. Rien n'est résolu ici
 * (v16m : plus de cast immédiat) ; la valeur est inscrite. */
static int
AnnotateObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Obj *res = NULL;

    (void) clientData;
    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 1, objv, "type value");
	return TCL_ERROR;
    }
    if (TclAnnotateWord(interp, objv[1], objv[2], 0, &res) != TCL_OK) {
	return TCL_ERROR;
    }
    if (TCL_WORD_P(res)) {
	TclFreshWord = res;		/* passe le retour d'appel une fois */
    }
    Tcl_SetObjResult(interp, res);
    return TCL_OK;
}

/*
 * type {T}mot (v16m) : le cast explicite. La commande reçoit le mot, elle
 * résout son annotation comme un constructeur sans contexte : un type connu
 * valide et caste, sinon erreur. Rend TCL_CONTINUE si objPtr n'a aucune
 * annotation en attente.
 */
int
TclAnnotCastWord(Tcl_Interp *interp, Tcl_Obj *objPtr, Tcl_Obj **resultPtr)
{
    Tcl_Obj *t, *n, *pend, *res = NULL;
    Tcl_Size np = 0;

    if (!HasFresh(objPtr, &t, &n)) {
	return TCL_CONTINUE;
    }
    pend = PendingOf(objPtr, 0);
    Tcl_IncrRefCount(pend);
    Tcl_ListObjLength(NULL, pend, &np);
    if (np > 0) {
	Tcl_Obj *top;
	TclType *tp = NULL;
	int v, cls;

	Tcl_ListObjIndex(NULL, pend, np - 1, &top);
	cls = TclAnnotClassify(interp, top, NULL, &tp, &v);
	if (cls == ANN_BAD) {
	    Tcl_Size bl;
	    const char *bt = Tcl_GetStringFromObj(top, &bl);

	    (void) TclTypeParse(interp, bt, bl);	/* le message */
	    Tcl_DecrRefCount(pend);
	    return TCL_ERROR;
	}
	if (cls != ANN_TYPE) {
	    if (cls != ANN_LOCAL) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"unknown type \"%s\"", Tcl_GetString(top)));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "UNKNOWN",
			(char *) NULL);
	    } else {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"\"%s\" is not a type: \"type\" casts to a type",
			Tcl_GetString(top)));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "NOTATYPE",
			(char *) NULL);
	    }
	    Tcl_DecrRefCount(pend);
	    return TCL_ERROR;
	}
    }
    Tcl_DecrRefCount(pend);
    /* v18h : type {T}$x donne le type sans convertir (type assign) ;
     * convertir, c'est type cast */
    if (TclAnnotSettle(interp, objPtr, NULL, 0, &res) != TCL_OK) {
	return TCL_ERROR;
    }
    *resultPtr = res;
    return TCL_OK;
}

/* ::tcl::annotraw type value : annotation BRUTE d'un suffixe littéral
 * ({int}5, {int}x) : jamais validée ici, le type peut ne pas exister
 * encore ; elle est résolue à la consommation. */
static int
AnnotRawObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Obj *res;

    (void) clientData;
    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 1, objv, "type value");
	return TCL_ERROR;
    }
    if (TclAnnotateWord(interp, objv[1], objv[2], 1, &res) != TCL_OK) {
	return TCL_ERROR;			/* v18j : TclAnnotSubstText */
    }
    if (TCL_WORD_P(res)) {
	TclFreshWord = res;
    }
    Tcl_SetObjResult(interp, res);
    return TCL_OK;
}

/*
 * Vrai si l'annotation a été ÉCRITE dans le source ({T}M, {}M) : un texte de
 * type brut, pas encore résolu. Une valeur substituée ($nm) porte au plus un
 * type résolu ou des notes : pour un NOM de variable, elle ne déclare rien.
 */
int
TclAnnotIsSourceRaw(Tcl_Obj *objPtr)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(objPtr, ir_);
    Tcl_Obj *t, *n;

    if (ir == NULL) {
	return 0;
    }
    TclAnnotViewTN(ir, &t, &n);
    return t != NULL && !TclAnnotIsTypeRef(t);
}

/* v16z : le texte brut d'une annotation écrite ({T}M), sans note ; NULL
 * sinon. Non possédé. */
Tcl_Obj *
TclAnnotRawText(Tcl_Obj *objPtr)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(objPtr, ir_);
    Tcl_Obj *t, *n;

    if (ir == NULL) {
	return NULL;
    }
    TclAnnotViewTN(ir, &t, &n);
    return (t != NULL && n == NULL && !TclAnnotIsTypeRef(t)) ? t : NULL;
}

/* Vrai si la valeur n'a que des notes (aucun type résolu ni brut). */
int
TclAnnotIsNoteOnly(Tcl_Obj *objPtr)
{
    TclAnnotView ir_[1], *ir = TclAnnotGetView(objPtr, ir_);
    Tcl_Obj *t, *n;

    if (ir == NULL) {
	return 0;
    }
    TclAnnotViewTN(ir, &t, &n);
    return t == NULL && n != NULL;
}

/*
 * Affichage symétrique autour de « @ » (withNotes) : le type résolu de l'extérieur vers
 * l'intérieur, puis les notes de la plus ancienne (intérieure) à la plus
 * récente (extérieure) : list.int@mm.hello. Sans note : list.int. Sans type
 * résolu : @mm. Valeur non annotée : chaîne vide. Rend un objet neuf.
 */
Tcl_Obj *
TclAnnotDisplay(Tcl_Interp *interp, Tcl_Obj *objPtr, int withNotes)
{
    Tcl_Obj *norm, *res = Tcl_NewObj(), *raw = NULL, *content, *notes, *j;
    TclType *tp = NULL;
    int variant = -1, kind;
    TclAnnotView ir_[1], *ir;
    Tcl_Obj *t, *n;

    norm = TclAnnotNormalize(interp, objPtr);
    Tcl_IncrRefCount(norm);
    ir = TclAnnotGetView(norm, ir_);
    if (ir != NULL) {
	TclAnnotViewTN(ir, &t, &n);
	kind = TclAnnotInfo(norm, &content, &tp, &variant, &raw);
	if (kind == 1) {
	    Tcl_AppendToObj(res, tp->name, TCL_AUTO_LENGTH);
	    if (TclSumTagged(tp)) {
		variant = TclSumDecode(tp, content, NULL);	/* v16w */
	    }
	    if (tp->variantOf != NULL) {
		/* v18b : S/v (son nom dit déjà la variante) */
		TclAppendPayloadChain(res, tp, variant, content);
	    } else if (tp->kind == TCLT_SUM && variant >= 0
		    && variant < (int) tp->nfields
		    && tp->fields[variant].name != NULL) {
		Tcl_AppendToObj(res, "/", 1);
		Tcl_AppendObjToObj(res, tp->fields[variant].name);
		TclAppendPayloadChain(res, tp, variant, content);
	    } else if (tp->kind == TCLT_SUM && variant >= 0
		    && variant < (int) tp->nfields
		    && tp->fields[variant].literal != NULL) {
		/* v18b : un littéral est une variante à valeur unique :
		 * opt(int)/none, E/on, binop/"+" */
		Tcl_DString mn;

		Tcl_DStringInit(&mn);
		Tcl_DStringAppend(&mn, "/", 1);
		TclTypeAppendMemberName(&mn, Tcl_GetString(
			tp->fields[variant].literal));
		Tcl_AppendToObj(res, Tcl_DStringValue(&mn),
			Tcl_DStringLength(&mn));
		Tcl_DStringFree(&mn);
	    }
	}
	/* Une annotation en attente (même un type connu, pas encore résolu
	 * par un constructeur) appartient à la pile, pas au type. */
	(void) t;
	(void) n;
	(void) raw;
	notes = TclAnnotPendingOfEx(norm, 0, 1);
	Tcl_IncrRefCount(notes);
	if (withNotes) {
	    Tcl_Size nn = 0;

	    Tcl_ListObjLength(NULL, notes, &nn);
	    if (nn > 0) {
		j = TclAnnotNotesJoined(notes);
		Tcl_AppendToObj(res, "@", 1);
		Tcl_AppendObjToObj(res, j);
		TclDiscard(j);
	    }
	}
	Tcl_DecrRefCount(notes);
    }
    Tcl_DecrRefCount(norm);
    return res;
}

/* --------------------------------------------------------------------
 * v16y : type debug, les notes d'instrument
 *
 *	type debug on : une trace sur toutes les commandes de l'interpréteur
 *	(Tcl_CreateObjTrace2, sans mise en ligne : chaque commande passe par
 *	elle). Avant chaque commande, les notes "@nom" de ses arguments
 *	appellent le crochet (::tcl::typedebug::hit par défaut) avec la note,
 *	les mots de la commande et l'indice de l'argument. Le crochet tourne
 *	sans trace ; s'il rend une erreur, la commande ne s'exécute pas.
 * -------------------------------------------------------------------- */

/*
 * Les proto-types : une note dont le nom n'est pas (encore) un type. En
 * mode de mise au point, chaque nom vu est inventorié : combien de fois,
 * où la première fois, par quelles commandes, quelques valeurs. Quand le
 * type est défini, ces valeurs sont vérifiées après coup.
 */
#define PROTO_MAX_SAMPLES 3
#define PROTO_MAX_CMDS 4

typedef struct Proto {
    Tcl_WideInt count;
    Tcl_Obj *where;		/* "fichier:ligne" de la première vue */
    Tcl_Obj *cmds;		/* liste, distincts */
    Tcl_Obj *samples;		/* liste, distincts */
} Proto;

typedef struct TypeDebug {
    Tcl_Trace trace;		/* NULL : éteint */
    int busy;			/* dans le crochet */
    int stepNext;		/* arrêt à la prochaine commande (pas à pas) */
    Tcl_Obj *hook;		/* préfixe de commande */
    Tcl_HashTable protos;	/* nom -> Proto* */
} TypeDebug;

static void
ProtosClear(TypeDebug *dd)
{
    Tcl_HashSearch search;
    Tcl_HashEntry *hPtr;

    for (hPtr = Tcl_FirstHashEntry(&dd->protos, &search); hPtr != NULL;
	    hPtr = Tcl_NextHashEntry(&search)) {
	Proto *pr = (Proto *) Tcl_GetHashValue(hPtr);

	Tcl_DecrRefCount(pr->where);
	Tcl_DecrRefCount(pr->cmds);
	Tcl_DecrRefCount(pr->samples);
	Tcl_Free(pr);
    }
    Tcl_DeleteHashTable(&dd->protos);
    Tcl_InitHashTable(&dd->protos, TCL_STRING_KEYS);
}

static void
TypeDebugDelete(void *clientData, Tcl_Interp *interp)
{
    TypeDebug *dd = (TypeDebug *) clientData;

    if (dd->trace != NULL) {
	/* l'interpréteur est détruit, trace posée : elle part avant dd */
	Tcl_DeleteTrace(interp, dd->trace);
	dd->trace = NULL;
    }
    if (dd->hook != NULL) {
	Tcl_DecrRefCount(dd->hook);
    }
    ProtosClear(dd);
    Tcl_DeleteHashTable(&dd->protos);
    Tcl_Free(dd);
}

/* Ajoute obj à la liste (sans doublon, au plus max éléments). */
static void
ListAddDistinct(Tcl_Obj *list, Tcl_Obj *obj, Tcl_Size max)
{
    Tcl_Size n, k;
    Tcl_Obj **v;
    const char *s = Tcl_GetString(obj);

    if (Tcl_ListObjGetElements(NULL, list, &n, &v) != TCL_OK || n >= max) {
	return;
    }
    for (k = 0; k < n; k++) {
	if (strcmp(Tcl_GetString(v[k]), s) == 0) {
	    return;
	}
    }
    Tcl_ListObjAppendElement(NULL, list, obj);
}

static TypeDebug *
GetTypeDebug(Tcl_Interp *interp)
{
    TypeDebug *dd = (TypeDebug *) Tcl_GetAssocData(interp, "tclTypeDebug",
	    NULL);

    if (dd == NULL) {
	dd = (TypeDebug *) Tcl_Alloc(sizeof(TypeDebug));
	dd->trace = NULL;
	dd->busy = 0;
	dd->stepNext = 0;
	dd->hook = Tcl_NewStringObj("::tcl::typedebug::hit", -1);
	Tcl_IncrRefCount(dd->hook);
	Tcl_InitHashTable(&dd->protos, TCL_STRING_KEYS);
	Tcl_SetAssocData(interp, "tclTypeDebug", TypeDebugDelete, dd);
    }
    return dd;
}

/* "fichier:ligne" de la commande tracée, par le script (référence
 * comptée pour l'appelant). */
static Tcl_Obj *
ProtoWhere(Tcl_Interp *interp, TypeDebug *dd)
{
    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);
    Tcl_Obj *res;

    dd->busy++;
    if (Tcl_EvalEx(interp, "::tcl::typedebug::where 2", -1, 0) == TCL_OK) {
	res = Tcl_GetObjResult(interp);
    } else {
	res = Tcl_NewStringObj("?", 1);
    }
    Tcl_IncrRefCount(res);
    dd->busy--;
    (void) Tcl_RestoreInterpState(interp, st);
    return res;			/* une référence pour l'appelant */
}

/* Un proto-type vu en argument i de la commande objv. */
static int
ProtoSeen(Tcl_Interp *interp, TypeDebug *dd, const char *name, Tcl_Size objc,
	Tcl_Obj *const objv[], Tcl_Size i)
{
    int isNew;
    Tcl_HashEntry *hPtr = Tcl_CreateHashEntry(&dd->protos, name, &isNew);
    Proto *pr;
    Tcl_Obj *sample;

    (void) objc;
    if (isNew) {
	pr = (Proto *) Tcl_Alloc(sizeof(Proto));
	pr->count = 0;
	pr->cmds = Tcl_NewListObj(0, NULL);
	pr->samples = Tcl_NewListObj(0, NULL);
	Tcl_IncrRefCount(pr->cmds);
	Tcl_IncrRefCount(pr->samples);
	pr->where = ProtoWhere(interp, dd);
	Tcl_SetHashValue(hPtr, pr);
    }
    pr = (Proto *) Tcl_GetHashValue(hPtr);
    pr->count++;
    ListAddDistinct(pr->cmds, objv[0], PROTO_MAX_CMDS);
    {
	Tcl_Size sl, n, k;
	const char *ss = Tcl_GetStringFromObj(objv[i], &sl);
	Tcl_Obj **v, *pair[2];

	Tcl_ListObjGetElements(NULL, pr->samples, &n, &v);
	if (n >= PROTO_MAX_SAMPLES) {
	    return TCL_OK;
	}
	for (k = 0; k < n; k++) {
	    Tcl_Obj *s0;
	    Tcl_Size l0;
	    const char *p0;

	    Tcl_ListObjIndex(NULL, v[k], 0, &s0);
	    p0 = Tcl_GetStringFromObj(s0, &l0);
	    if (l0 == sl && memcmp(p0, ss, sl) == 0) {
		return TCL_OK;
	    }
	}
	/* une valeur nouvelle : avec son lieu */
	sample = Tcl_NewStringObj(ss, sl);
	pair[0] = sample;
	if (n == 0) {
	    pair[1] = pr->where;
	    Tcl_IncrRefCount(pair[1]);
	} else {
	    pair[1] = ProtoWhere(interp, dd);
	}
	Tcl_ListObjAppendElement(NULL, pr->samples, Tcl_NewListObj(2, pair));
	Tcl_DecrRefCount(pair[1]);
    }
    return TCL_OK;
}

/*
 * L'inventaire : nom -> {count N where F:L commands {...} samples {...}
 * status S}. S : "note" (pas un type), "ok" (le type est défini et les
 * valeurs vues y entrent), "mismatch" (suivi de errors {{valeur message}...}).
 */
static Tcl_Obj *
ProtosReport(Tcl_Interp *interp, TypeDebug *dd)
{
    Tcl_Obj *res = Tcl_NewDictObj();
    Tcl_HashSearch search;
    Tcl_HashEntry *hPtr;

    for (hPtr = Tcl_FirstHashEntry(&dd->protos, &search); hPtr != NULL;
	    hPtr = Tcl_NextHashEntry(&search)) {
	Proto *pr = (Proto *) Tcl_GetHashValue(hPtr);
	Tcl_Obj *name = Tcl_NewStringObj(
		(const char *) Tcl_GetHashKey(&dd->protos, hPtr), -1);
	Tcl_Obj *e = Tcl_NewDictObj();
	TclType *tp = NULL;
	int v = -1;
	const char *status = "note";

	Tcl_IncrRefCount(name);
	Tcl_DictObjPut(NULL, e, Tcl_NewStringObj("count", -1),
		Tcl_NewWideIntObj(pr->count));
	Tcl_DictObjPut(NULL, e, Tcl_NewStringObj("where", -1), pr->where);
	Tcl_DictObjPut(NULL, e, Tcl_NewStringObj("commands", -1), pr->cmds);
	Tcl_DictObjPut(NULL, e, Tcl_NewStringObj("samples", -1), pr->samples);
	if (TclAnnotClassify(interp, name, NULL, &tp, &v) == ANN_TYPE
		&& tp != NULL) {
	    Tcl_Obj *errs = Tcl_NewListObj(0, NULL), **sv;
	    Tcl_Size ns, k;

	    Tcl_ListObjGetElements(NULL, pr->samples, &ns, &sv);
	    for (k = 0; k < ns; k++) {
		Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);
		Tcl_Obj *s0, *w0, *plain;
		int vo = -1;

		Tcl_ListObjIndex(NULL, sv[k], 0, &s0);
		Tcl_ListObjIndex(NULL, sv[k], 1, &w0);
		plain = Tcl_NewStringObj(Tcl_GetString(s0), -1);
		Tcl_IncrRefCount(plain);
		if (TclTypeValidate(interp, tp, plain, v, &vo) != TCL_OK) {
		    Tcl_Obj *trip[3];

		    trip[0] = s0;
		    trip[1] = w0;
		    trip[2] = Tcl_GetObjResult(interp);
		    Tcl_ListObjAppendElement(NULL, errs, Tcl_NewListObj(3, trip));
		}
		Tcl_DecrRefCount(plain);
		(void) Tcl_RestoreInterpState(interp, st);
	    }
	    Tcl_ListObjLength(NULL, errs, &ns);
	    status = ns ? "mismatch" : "ok";
	    if (ns) {
		Tcl_DictObjPut(NULL, e, Tcl_NewStringObj("errors", -1), errs);
	    } else {
		Tcl_DecrRefCount(errs);
	    }
	}
	Tcl_DictObjPut(NULL, e, Tcl_NewStringObj("status", -1),
		Tcl_NewStringObj(status, -1));
	Tcl_DictObjPut(NULL, res, name, e);
	Tcl_DecrRefCount(name);
    }
    return res;
}

static int
TypeDebugTrace(void *clientData, Tcl_Interp *interp, Tcl_Size level,
	const char *command, Tcl_Command cmd, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    TypeDebug *dd = (TypeDebug *) clientData;
    Tcl_Size i, k, nn;
    Tcl_Obj *notes, **nv;
    int rc = TCL_OK;

    (void) level;
    (void) command;
    (void) cmd;
    if (dd->busy) {
	return TCL_OK;
    }
    if (dd->stepNext) {
	/* pas à pas : la commande suivante, quelles que soient ses notes */
	Tcl_Obj *call;
	Tcl_InterpState st;

	dd->stepNext = 0;
	call = Tcl_DuplicateObj(dd->hook);
	Tcl_IncrRefCount(call);
	Tcl_ListObjAppendElement(NULL, call, Tcl_NewStringObj("@next", -1));
	Tcl_ListObjAppendElement(NULL, call, Tcl_NewListObj(objc, objv));
	Tcl_ListObjAppendElement(NULL, call, Tcl_NewWideIntObj(0));
	st = Tcl_SaveInterpState(interp, TCL_OK);
	dd->busy = 1;
	rc = Tcl_EvalObjEx(interp, call, TCL_EVAL_DIRECT);
	dd->busy = 0;
	Tcl_DecrRefCount(call);
	if (rc == TCL_ERROR) {
	    Tcl_DiscardInterpState(st);
	    return rc;
	}
	rc = Tcl_RestoreInterpState(interp, st);
	if (dd->stepNext) {
	    return rc;		/* l'arrêt suivant vaut pour celle-ci aussi */
	}
    }
    for (i = 1; i < objc && rc == TCL_OK; i++) {
	if (!TclIsAnnotated(objv[i])) {
	    continue;
	}
	notes = TclAnnotPendingOfEx(objv[i], 0, 1);
	Tcl_IncrRefCount(notes);
	if (Tcl_ListObjGetElements(NULL, notes, &nn, &nv) == TCL_OK) {
	    for (k = 0; k < nn && rc == TCL_OK; k++) {
		const char *nt = Tcl_GetString(nv[k]);
		Tcl_Obj *call, *words;
		Tcl_InterpState st;

		if (nt[0] != '@' || nt[1] == '\0') {
		    if (TclAnnotClassify(interp, nv[k], NULL, NULL, NULL)
			    == ANN_UNKNOWN) {
			rc = ProtoSeen(interp, dd, nt, objc, objv, i);
		    }
		    continue;
		}
		words = Tcl_NewListObj(objc, objv);
		call = Tcl_DuplicateObj(dd->hook);
		Tcl_IncrRefCount(call);
		Tcl_ListObjAppendElement(NULL, call, nv[k]);
		Tcl_ListObjAppendElement(NULL, call, words);
		Tcl_ListObjAppendElement(NULL, call, Tcl_NewWideIntObj(i));
		st = Tcl_SaveInterpState(interp, TCL_OK);
		dd->busy = 1;
		rc = Tcl_EvalObjEx(interp, call, TCL_EVAL_DIRECT);
		dd->busy = 0;
		Tcl_DecrRefCount(call);
		if (rc == TCL_ERROR) {
		    Tcl_DiscardInterpState(st);
		} else {
		    rc = Tcl_RestoreInterpState(interp, st);
		}
	    }
	}
	Tcl_DecrRefCount(notes);
    }
    return rc;
}

static void
TypeDebugTraceDelete(void *clientData)
{
    TypeDebug *dd = (TypeDebug *) clientData;

    dd->trace = NULL;
}

/* Les procédures Tcl du crochet par défaut, de son invite et de la console
 * Tk : tclTypeDebug.tcl, mis en chaîne C par gen_typedebug.tcl. */
#include "tclTypeDebug.h"

static int
TypeDebugLoad(Tcl_Interp *interp)
{
    return Tcl_EvalEx(interp, typeDebugScript, -1, TCL_EVAL_GLOBAL);
}

/*
 * type debug ?on|off? ; type debug hook ?CMD?
 */
int
TclTypeDebugCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    TypeDebug *dd = GetTypeDebug(interp);
    const char *w;

    if (objc == 2) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj(dd->trace ? "on" : "off",
		-1));
	return TCL_OK;
    }
    w = Tcl_GetString(objv[2]);
    if (objc == 3 && strcmp(w, "on") == 0) {
	if (dd->trace == NULL) {
	    if (TypeDebugLoad(interp) != TCL_OK) {
		return TCL_ERROR;
	    }
	    Tcl_EvalEx(interp, "::tcl::typedebug::reset", -1, TCL_EVAL_GLOBAL);
	    dd->trace = Tcl_CreateObjTrace2(interp, 0, 0, TypeDebugTrace, dd,
		    TypeDebugTraceDelete);
	}
	Tcl_ResetResult(interp);
	return TCL_OK;
    }
    if (objc == 3 && strcmp(w, "off") == 0) {
	if (dd->trace != NULL) {
	    Tcl_DeleteTrace(interp, dd->trace);
	    dd->trace = NULL;
	}
	return TCL_OK;
    }
    if ((objc == 3 || objc == 4) && strcmp(w, "hook") == 0) {
	if (objc == 4) {
	    Tcl_DecrRefCount(dd->hook);
	    dd->hook = Tcl_DuplicateObj(objv[3]);
	    Tcl_IncrRefCount(dd->hook);
	}
	Tcl_SetObjResult(interp, dd->hook);
	return TCL_OK;
    }
    if (objc == 3 && strcmp(w, "notes") == 0) {
	Tcl_SetObjResult(interp, ProtosReport(interp, dd));
	return TCL_OK;
    }
    if (objc == 3 && strcmp(w, "next") == 0) {
	/* (du crochet) arrêt à la prochaine commande */
	dd->stepNext = (dd->trace != NULL);
	return TCL_OK;
    }
    if (objc == 3 && strcmp(w, "clear") == 0) {
	ProtosClear(dd);
	return TCL_OK;
    }
    if (objc == 3 && strcmp(w, "report") == 0) {
	Tcl_Obj *call[3];
	int rc;

	if (TypeDebugLoad(interp) != TCL_OK) {
	    return TCL_ERROR;
	}
	call[0] = Tcl_NewStringObj("::tcl::typedebug::report", -1);
	call[1] = ProtosReport(interp, dd);
	call[2] = TclTypesNames(interp);
	for (rc = 0; rc < 3; rc++) {
	    Tcl_IncrRefCount(call[rc]);
	}
	dd->busy++;
	rc = Tcl_EvalObjv(interp, 3, call, 0);
	dd->busy--;
	Tcl_DecrRefCount(call[0]);
	Tcl_DecrRefCount(call[1]);
	Tcl_DecrRefCount(call[2]);
	return rc;
    }
    if (strcmp(w, "when") == 0 || strcmp(w, "console") == 0) {
	/* type debug when ?NOTE ?EXPR?? ; type debug console ?on|off? : dans
	 * le script */
	Tcl_Obj *call;
	int rc;

	if (TypeDebugLoad(interp) != TCL_OK) {
	    return TCL_ERROR;
	}
	call = Tcl_ObjPrintf("::tcl::typedebug::%s", w);
	call = Tcl_NewListObj(1, &call);
	Tcl_IncrRefCount(call);
	Tcl_ListObjReplace(NULL, call, 1, 0, objc - 3, objv + 3);
	dd->busy++;
	rc = Tcl_EvalObjEx(interp, call, TCL_EVAL_GLOBAL);
	dd->busy--;
	Tcl_DecrRefCount(call);
	return rc;
    }
    Tcl_WrongNumArgs(interp, 2, objv, "?on|off? | next | hook ?command? | "
	    "when ?note ?expr?? | console ?on|off? | notes | report | clear");
    return TCL_ERROR;
}


/* ====================================================================
 * L'enveloppe de MOT (10 décembre, TIP 1 § 3.8)
 * ====================================================================
 *
 * Une préposition ({~}, {-v}) ou un adverbe (sur le premier mot) écrits par
 * la syntaxe. Le contenu se partage ; l'enveloppe appartient au mot. Une
 * substitution livre le contenu (TCL_WORD_PRONOUN : chargements du bytecode,
 * retour d'appel, TclSubstTokens) ; la syntaxe livre l'enveloppe (le préfixe,
 * {*}, l'évaluation d'une liste). Le verbe régit ses prépositions et ses
 * adverbes (TclSetCommandAnnotations) ; les autres sont refusées avant
 * l'appel (TclAnnotCheckRection, depuis EvalObjvCore).
 */

size_t TclWordLive = 0;
#if defined(_MSC_VER)
__declspec(thread) Tcl_Obj *TclFreshWord = NULL;
#else
__thread Tcl_Obj *TclFreshWord = NULL;
#endif

static void
FreeWord(Tcl_Obj *o)
{
    Tcl_Obj *c = TCL_WORD_CONTENT(o), *h = TCL_WORD_HEAD(o);

    Tcl_DecrRefCount(c);
    Tcl_DecrRefCount(h);
    __atomic_fetch_sub(&TclWordLive, 1, __ATOMIC_RELAXED);
    o->typePtr = NULL;
}

static void
DupWord(Tcl_Obj *src, Tcl_Obj *dup)
{
    Tcl_Obj *c = TCL_WORD_CONTENT(src), *h = TCL_WORD_HEAD(src);

    Tcl_IncrRefCount(c);
    Tcl_IncrRefCount(h);
    dup->internalRep.twoPtrValue.ptr1 = c;
    dup->internalRep.twoPtrValue.ptr2 = h;
    dup->typePtr = &tclWordObjType;
    __atomic_fetch_add(&TclWordLive, 1, __ATOMIC_RELAXED);
}

static void
UpdateStringOfWord(Tcl_Obj *o)
{
    Tcl_Size l;
    const char *b = Tcl_GetStringFromObj(TCL_WORD_CONTENT(o), &l);

    Tcl_InitStringRep(o, b, l);
}


/*
 * La tête d'un mot SUBSTITUÉ ({m}$t) garde, en représentation interne, la
 * pile que l'annotation aurait faite (TclAnnotateValue : la tête en attente
 * au-dessus des types et notes de la valeur). Les lecteurs (vue
 * d'annotation) lisent cette pile ; le pronom rend la valeur d'origine.
 */
static void
FreeWordHead(Tcl_Obj *o)
{
    Tcl_DecrRefCount((Tcl_Obj *) o->internalRep.twoPtrValue.ptr1);
    o->typePtr = NULL;
}

static void
DupWordHead(Tcl_Obj *src, Tcl_Obj *dup)
{
    Tcl_Obj *pile = (Tcl_Obj *) src->internalRep.twoPtrValue.ptr1;

    Tcl_IncrRefCount(pile);
    dup->internalRep.twoPtrValue.ptr1 = pile;
    dup->internalRep.twoPtrValue.ptr2 = NULL;
    dup->typePtr = src->typePtr;
}

const Tcl_ObjType tclWordHeadObjType = {
    "wordhead", FreeWordHead, DupWordHead, NULL, NULL, TCL_OBJTYPE_V0
};

Tcl_Obj *
TclNewWordEnvelope(Tcl_Obj *head, Tcl_Obj *content, int fresh)
{
    Tcl_Obj *o;

    if (TCL_WORD_P(content)) {
	content = TCL_WORD_CONTENT(content);	/* jamais deux couches */
    }
    TclNewObj(o);
    TclInvalidateStringRep(o);
    Tcl_IncrRefCount(content);
    Tcl_IncrRefCount(head);
    o->internalRep.twoPtrValue.ptr1 = content;
    o->internalRep.twoPtrValue.ptr2 = head;
    if (fresh) {
	TclFreshWord = o;
    }
    o->typePtr = &tclWordObjType;
    __atomic_fetch_add(&TclWordLive, 1, __ATOMIC_RELAXED);
    return o;
}

/*
 * {X}valeur écrit par la syntaxe : une enveloppe de mot si X est une
 * préposition (un texte que la grammaire des types refuse : {~}, {-v},
 * {what?}), NULL sinon (type, note, étiquette {/nom}, sections : le
 * mécanisme des annotations, inchangé).
 */
/*
 * La tête d'un mot écrit, {X}valeur, va dans une enveloppe de mot (TIP 1
 * § 3.8 ; 10 décembre : toutes les têtes, préposition, type en attente ou
 * nom inconnu : seul le verbe dit ce qu'elle est). Restent hors du mot :
 * les sections ({X{}}, {X{ }n}, {{}n} : type explicite et notes, des
 * données), les formes anciennes {T@n}, la marque vide
 * {}, et un texte à accolades ({{*}list.int} : un type composé).
 */
static int IsWordHead(Tcl_Interp *interp, Tcl_Obj *text);
extern int TclTypeParsesQuietly(Tcl_Interp *interp, const char *tt,
	Tcl_Size tl);			/* tclTypeFamily.c */

/*
 * Les têtes qualifiées (TIP 1 § 3.9) : {X(p)}mot, la forme d'une famille.
 * Le noyau X est le texte qui précède la parenthèse ; les paramètres p,
 * entre parenthèses (clé=valeur, drapeaux nus, séparés par des virgules),
 * sont lus par la commande. Une tête n'est jamais à la fois préposition et
 * type : c'est le receveur qui dit ce qu'il attend. TclWordHeadCore coupe
 * toute forme X(p) ; elle ne sert qu'à comparer une tête à une table de
 * rection, où un texte de type échoue de toute façon, les contextes de type
 * lisant le texte entier. À la création du mot (QualifiedHead, avec
 * l'interpréteur), un texte de type ou une famille déclarée n'est pas une
 * tête qualifiée : elf(2), int(u,8), list(3) restent des types.
 */

/* La parenthèse ouvrante des paramètres de t (t finit par la fermante qui
 * lui répond), ou -1 : t n'a pas la forme X(p). */
static Tcl_Size
HeadParen(const char *t, Tcl_Size len)
{
    Tcl_Size i, open = -1;
    int depth = 0;

    if (len < 3 || t[len - 1] != ')' || t[0] == '(') {
	return -1;
    }
    for (i = 0; i < len; i++) {
	if (t[i] == '(') {
	    if (depth++ == 0 && open < 0) {
		open = i;
	    }
	} else if (t[i] == ')') {
	    if (--depth < 0) {
		return -1;
	    }
	    if (depth == 0 && i != len - 1) {
		return -1;		/* X(a)b : pas la forme d'une famille */
	    }
	} else if (open < 0 && strchr("{}[]$\"\\ \t\n\r", t[i]) != NULL) {
	    return -1;			/* le noyau : un signe, sans blanc */
	}
    }
    return (depth == 0 && open > 0) ? open : -1;
}

/* Le noyau d'un texte de tête : 1 si la tête a des paramètres. */
static int
HeadCore(const char *t, Tcl_Size len, const char **coreP, Tcl_Size *coreLenP)
{
    Tcl_Size p = HeadParen(t, len);

    *coreP = t;
    *coreLenP = (p > 0) ? p : len;
    return p > 0;
}

/*
 * Une tête qualifiée ? La forme X(p), le noyau une tête simple et non un
 * type, le texte entier non plus.
 */
static int
QualifiedHead(Tcl_Interp *interp, const char *t, Tcl_Size len)
{
    const char *core;
    Tcl_Size cl;
    Tcl_Obj *co;
    int ok;

    if (HeadCore(t, len, &core, &cl) == 0) {
	return 0;
    }
    co = Tcl_NewStringObj(core, cl);
    Tcl_IncrRefCount(co);
    ok = IsWordHead(interp, co);
    Tcl_DecrRefCount(co);
    return ok && !TclTypeParsesQuietly(interp, core, cl)
	    && !TclTypeIsFamilyName(interp, core, cl)
	    && !TclTypeParsesQuietly(interp, t, len);
}

/* Le noyau de la tête d'un mot (pointe dans son texte). */
const char *
TclWordHeadCore(Tcl_Obj *head, Tcl_Size *lenPtr)
{
    Tcl_Size len, cl;
    const char *t = Tcl_GetStringFromObj(head, &len), *core;

    if (HeadCore(t, len, &core, &cl) > 0) {
	*lenPtr = cl;
	return core;
    }
    *lenPtr = len;
    return t;
}

/* Le noyau en objet (neuf, sans référence, si la tête est qualifiée). */
static Tcl_Obj *
WordHeadCoreObj(Tcl_Obj *head)
{
    Tcl_Size cl;
    const char *core = TclWordHeadCore(head, &cl);

    return (cl == head->length && core == head->bytes) ? head
	    : Tcl_NewStringObj(core, cl);
}

static int
HeadCoreIs(Tcl_Obj *head, const char *s)
{
    Tcl_Size cl;
    const char *core = TclWordHeadCore(head, &cl);

    return (Tcl_Size) strlen(s) == cl && memcmp(core, s, cl) == 0;
}

/* Les paramètres de t, X(p), dans dict. */
static int
HeadParams(Tcl_Interp *interp, const char *t, Tcl_Size len, Tcl_Obj *dict)
{
    Tcl_Size p = HeadParen(t, len), n, i;
    Tcl_Obj *text, *leaves, **lv;

    if (p < 0) {
	return TCL_OK;
    }
    text = Tcl_NewStringObj(t + p + 1, len - p - 2);
    Tcl_IncrRefCount(text);
    leaves = TclAnnotNotesParse(interp, text);
    Tcl_DecrRefCount(text);
    if (leaves == NULL) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(leaves);
    Tcl_ListObjGetElements(NULL, leaves, &n, &lv);
    for (i = 0; i < n; i++) {
	Tcl_Obj **f, *key, **pv;
	Tcl_Size nf, np, j;
	int has = 0;

	Tcl_ListObjGetElements(NULL, lv[i], &nf, &f);
	if (nf < 3) {
	    continue;
	}
	Tcl_ListObjGetElements(NULL, f[0], &np, &pv);
	key = Tcl_NewObj();
	for (j = 0; j < np; j++) {
	    if (j > 0) {
		Tcl_AppendToObj(key, ".", 1);
	    }
	    Tcl_AppendObjToObj(key, pv[j]);
	}
	Tcl_GetBooleanFromObj(NULL, f[1], &has);
	Tcl_DictObjPut(NULL, dict, key, has ? f[2] : Tcl_NewObj());
    }
    Tcl_DecrRefCount(leaves);
    return TCL_OK;
}

/*
 * Les paramètres de la tête qualifiée d'un mot ({<<(enc=utf-8)}$t) : un dict
 * neuf, sans référence (vide si la tête n'en a pas, ou si le mot n'a pas de
 * tête). TCL_ERROR : des paramètres mal écrits.
 */
int
TclGetAnnotationParams(Tcl_Interp *interp, Tcl_Obj *objPtr,
	Tcl_Obj **paramsPtr)
{
    Tcl_Obj *dict = Tcl_NewDictObj();
    Tcl_Size len;
    const char *t;

    *paramsPtr = dict;
    if (!TCL_WORD_P(objPtr)) {
	return TCL_OK;
    }
    t = Tcl_GetStringFromObj(TCL_WORD_HEAD(objPtr), &len);
    if (HeadParams(interp, t, len, dict) != TCL_OK) {
	Tcl_DecrRefCount(dict);		/* refCount 0 -> libéré */
	*paramsPtr = NULL;
	return TCL_ERROR;
    }
    return TCL_OK;
}

static int
IsWordHead(Tcl_Interp *interp, Tcl_Obj *text)
{
    Tcl_Size len, hs, hl;
    const char *t = Tcl_GetStringFromObj(text, &len);
    Tcl_Obj *sn = NULL;
    int sec;

    if (interp != NULL && QualifiedHead(interp, t, len)) {
	return 1;			/* {<<(enc=utf-8)}$t : TIP 1 § 3.9 */
    }
    if (interp != NULL && len == 1 && t[0] == '"') {
	return 1;			/* {"}mot : exec, TIP 1 § 4.4 */
    }
    if (interp == NULL || len == 0
	    || TclAnnotLegacyAt(t, len) >= 0 || t[0] == '@'
	    || t[len - 1] == ':'
	    || strpbrk(t, "{}[]$\"\\ \t\n\r") != NULL) {
	return 0;			/* {@instrument} : une note ; {x:} : la
					 * forme ancienne d'étiquette */
    }
    sec = TclAnnotSections(NULL, t, len, &hs, &hl, &sn);
    TclDiscard(sn);
    return sec == 0;
}

/* La commande analysée a-t-elle un mot portant une préposition écrite ?
 * Alors elle n'est pas compilée en ligne : elle passe par l'appel, où sa
 * rection est vérifiée (TIP 1 § 3.8). set fait exception (il range). */
int
TclHasPrepositionWord(Tcl_Interp *interp, Tcl_Parse *parsePtr)
{
    Tcl_Token *tokenPtr = parsePtr->tokenPtr;
    Tcl_Size i;
    int found = 0;

    for (i = 0; i < parsePtr->numWords && !found; i++) {
	if (tokenPtr->type == TCL_TOKEN_WORD && tokenPtr->numComponents > 0
		&& tokenPtr[1].type == TCL_TOKEN_ANNOT
		&& tokenPtr[1].numComponents > 0) {
	    found = 1;			/* "X"word : la tête n'est connue qu'à
					 * l'exécution */
	} else if (tokenPtr->type == TCL_TOKEN_WORD
		&& tokenPtr->numComponents > 0
		&& tokenPtr[1].type == TCL_TOKEN_ANNOT) {
	    Tcl_Obj *text = Tcl_NewStringObj(tokenPtr[1].start,
		    tokenPtr[1].size);
	    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	    Tcl_IncrRefCount(text);
	    found = IsWordHead(interp, text);
	    Tcl_DecrRefCount(text);
	    Tcl_RestoreInterpState(interp, st);
	}
	tokenPtr += tokenPtr->numComponents + 1;
    }
    return found;
}

/*
 * La forme retirée {{X}p}mot (une tête portée par la tête, X un signe qui
 * est une tête de mot) : une erreur qui donne la forme famille {X(p)}.
 * Rend 1 (erreur posée) ou 0.
 */
static int
OldQualifiedHead(Tcl_Interp *interp, Tcl_Obj *text)
{
    Tcl_Size len, c, i;
    const char *t = Tcl_GetStringFromObj(text, &len);
    int depth = 0, ok;
    Tcl_Obj *co;

    if (interp == NULL || len < 4 || t[0] != '{') {
	return 0;
    }
    for (c = 0; c < len; c++) {
	if (t[c] == '{') {
	    depth++;
	} else if (t[c] == '}' && --depth == 0) {
	    break;
	}
    }
    if (c >= len - 1 || c < 2 || isalnum(UCHAR(t[1])) || (t[1] & 0x80)
	    || strchr("_:{*@/}", t[1]) != NULL) {
	return 0;
    }
    for (i = 1; i < c; i++) {
	if (strchr("{}[]$\"\\ \t\n\r", t[i]) != NULL) {
	    return 0;
	}
    }
    co = Tcl_NewStringObj(t + 1, c - 1);
    Tcl_IncrRefCount(co);
    ok = IsWordHead(interp, co);
    Tcl_DecrRefCount(co);
    if (!ok) {
	return 0;
    }
    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
	    "head {%s} is now written {%.*s(%s)}", t, (int) (c - 1), t + 1,
	    t + c + 1));
    Tcl_SetErrorCode(interp, "TCL", "ANNOT", "OLDFORM", (char *) NULL);
    return 1;
}

Tcl_Obj *
TclAnnotMakeWord(Tcl_Interp *interp, Tcl_Obj *text, Tcl_Obj *value)
{
    if (!IsWordHead(interp, text)) {
	return NULL;
    }
    return TclNewWordEnvelope(text, value, 0);
}

/*
 * Un mot écrit {X}valeur (::tcl::annotate, ::tcl::annotraw, TclSubstTokens) :
 * une enveloppe de mot si X est une tête simple ; sinon le chemin des
 * annotations (sections, étiquette, marque vide), inscrit comme frais.
 * literal : le suffixe est un littéral (le texte brut est gardé).
 */
int
TclAnnotateWord(Tcl_Interp *interp, Tcl_Obj *text, Tcl_Obj *value,
	int literal, Tcl_Obj **resultPtr)
{
    Tcl_Obj *tt = TclAnnotSubstText(interp, text), *pile, *head;
    Tcl_Size hl;
    const char *hs;
    int rc;

    if (tt == NULL) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(tt);
    if (OldQualifiedHead(interp, tt)) {
	Tcl_DecrRefCount(tt);
	return TCL_ERROR;
    }
    if (!IsWordHead(interp, tt)) {
	/* sections (notes, type explicite), marque vide, formes anciennes :
	 * des données, posées tout de suite ; rien n'expire */
	if (literal) {
	    *resultPtr = TclNewRawAnnotation(tt, value);
	    rc = TCL_OK;
	} else {
	    rc = TclAnnotateValue(interp, text, value, resultPtr);
	}
	Tcl_DecrRefCount(tt);
	return rc;
    }
    /* une tête : l'enveloppe de mot ; sa tête garde la pile que les
     * lecteurs liront (le texte brut d'un littéral, ou la tête en attente
     * au-dessus des types et notes d'une valeur substituée) */
    {
	/* une tête qualifiée : la pile porte le noyau (<<(enc=utf-8) : <<) ;
	 * un texte de type (elf(2), int(u,8)) reste entier */
	int qualified = QualifiedHead(interp, Tcl_GetString(tt), tt->length);
	Tcl_Obj *core = qualified ? WordHeadCoreObj(tt) : tt;

	Tcl_IncrRefCount(core);
	if (literal || qualified) {
	    pile = qualified ? TclNewRawAnnotation(core, value)
		    : TclNewRawAnnotation(tt, value);
	} else if (TclAnnotateValue(interp, text, value, &pile) != TCL_OK) {
	    Tcl_DecrRefCount(core);
	    Tcl_DecrRefCount(tt);
	    return TCL_ERROR;
	}
	Tcl_DecrRefCount(core);
    }
    hs = Tcl_GetStringFromObj(tt, &hl);
    head = Tcl_NewStringObj(hs, hl);
    Tcl_IncrRefCount(pile);
    head->internalRep.twoPtrValue.ptr1 = pile;
    head->internalRep.twoPtrValue.ptr2 = NULL;
    head->typePtr = &tclWordHeadObjType;
    Tcl_DecrRefCount(tt);
    *resultPtr = TclNewWordEnvelope(head, value, 0);
    return TCL_OK;
}


/* La tête d'une préposition : enveloppe de mot, ou (passerelle, tant que
 * notes et types gardent la fraîcheur) le texte brut d'une annotation
 * écrite en lettres ({eq}x). Non possédé ; NULL s'il n'y en a pas. */
Tcl_Obj *
TclGetLocalAnnotation(Tcl_Obj *objPtr)
{
    if (TCL_WORD_P(objPtr)) {
	return TCL_WORD_HEAD(objPtr);
    }
    return NULL;
}

static void
AppendChoices(Tcl_Obj *msg, const char *const *table, Tcl_Obj *list)
{
    Tcl_Size n = 0, i;
    Tcl_Obj **v = NULL;

    if (table != NULL) {
	while (table[n] != NULL) {
	    n++;
	}
    } else if (list != NULL) {
	Tcl_ListObjGetElements(NULL, list, &n, &v);
    }
    for (i = 0; i < n; i++) {
	const char *w = table ? table[i] : Tcl_GetString(v[i]);

	if (i > 0) {
	    Tcl_AppendToObj(msg, (i == n - 1) ? " or " : ", ", -1);
	}
	Tcl_AppendToObj(msg, w, -1);
    }
}

/* Calquée sur Tcl_GetIndexFromObj : *indexPtr = -1 sans préposition ; une
 * préposition hors table est une erreur. La passerelle {eq}x (lettres) ne
 * compte que si le texte est dans la table. */
int
TclGetAnnotationFromObj(Tcl_Interp *interp, Tcl_Obj *objPtr,
	const char *const *table, const char *msg, int flags, int *indexPtr)
{
    const char *h;
    int i;

    *indexPtr = -1;
    if (!TCL_WORD_P(objPtr)) {
	if (TclIsAnnotated(objPtr)) {
	    Tcl_Obj *raw = TclAnnotRawText(objPtr);

	    if (raw != NULL) {
		h = Tcl_GetString(raw);
		for (i = 0; table[i] != NULL; i++) {
		    if (strcmp(h, table[i]) == 0) {
			*indexPtr = i;
			break;
		    }
		}
	    }
	}
	return TCL_OK;
    }
    if (HeadCoreIs(TCL_WORD_HEAD(objPtr), "--")) {
	return TCL_OK;			/* {--} : admis partout, sans sens ici */
    }
    for (i = 0; table[i] != NULL; i++) {
	if (HeadCoreIs(TCL_WORD_HEAD(objPtr), table[i])) {
	    *indexPtr = i;		/* le noyau d'une tête qualifiée */
	    if (!(flags & TCL_ANNOT_PARAMS)
		    && strlen(Tcl_GetString(TCL_WORD_HEAD(objPtr)))
			    > strlen(table[i])) {	/* X(p) */
		/* des paramètres que la commande ne lit pas : une erreur,
		 * pas un passager ignoré (règle stricte) */
		Tcl_Obj *d, *key, *value;
		Tcl_DictSearch search;
		int done;

		if (TclGetAnnotationParams(interp, objPtr, &d) != TCL_OK) {
		    return TCL_ERROR;
		}
		Tcl_IncrRefCount(d);
		Tcl_DictObjFirst(NULL, d, &search, &key, &value, &done);
		if (!done) {
		    if (interp != NULL) {
			Tcl_SetObjResult(interp, Tcl_ObjPrintf(
				"unknown parameter \"%s\" on {%s}: it accepts none",
				Tcl_GetString(key), table[i]));
			Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "ANNOTATION",
				table[i], (char *) NULL);
		    }
		    Tcl_DictObjDone(&search);
		    Tcl_DecrRefCount(d);
		    return TCL_ERROR;
		}
		Tcl_DictObjDone(&search);
		Tcl_DecrRefCount(d);
	    }
	    return TCL_OK;
	}
    }
    h = Tcl_GetString(TCL_WORD_HEAD(objPtr));
    if (interp != NULL) {
	Tcl_Obj *m = Tcl_ObjPrintf("unknown %s \"%s\": must be ", msg, h);

	AppendChoices(m, table, NULL);
	Tcl_SetObjResult(interp, m);
	Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "ANNOTATION", h,
		(char *) NULL);
    }
    return TCL_ERROR;
}

/* La rection des verbes : par interpréteur, clé Command*. */
typedef struct {
    Tcl_Size epoch;
    int any;			/* tout admis (le verbe lit lui-même) */
    Tcl_Obj *preps;		/* liste, ou NULL : aucune */
    Tcl_Obj *advs;
    /* 17 déc. : la rection par paramètre d'une procédure qui déclare ses
     * marques ({{T}(marques)}nom) : la liste des marques de chaque position
     * (perPos), le nom de chaque position (perNames), la position de args
     * (restPos, -1 : aucune). NULL : la rection est globale. */
    Tcl_Obj *perPos;
    Tcl_Obj *perNames;
    Tcl_Size restPos;
    Tcl_Obj *restKeys;		/* 17 déc. : {dict…}args, les marques des
				 * clés et des valeurs, ou NULL */
    Tcl_Obj *restValues;
} Rection;

static void
RectionDelete(void *cd, Tcl_Interp *interp)
{
    Tcl_HashTable *t = (Tcl_HashTable *) cd;
    Tcl_HashSearch hs;
    Tcl_HashEntry *e;

    (void) interp;
    for (e = Tcl_FirstHashEntry(t, &hs); e; e = Tcl_NextHashEntry(&hs)) {
	Rection *r = (Rection *) Tcl_GetHashValue(e);

	if (r->preps) {
	    Tcl_DecrRefCount(r->preps);
	}
	if (r->advs) {
	    Tcl_DecrRefCount(r->advs);
	}
	if (r->perPos) {
	    Tcl_DecrRefCount(r->perPos);
	    Tcl_DecrRefCount(r->perNames);
	}
	if (r->restKeys) {
	    Tcl_DecrRefCount(r->restKeys);
	}
	if (r->restValues) {
	    Tcl_DecrRefCount(r->restValues);
	}
	Tcl_Free(r);
    }
    Tcl_DeleteHashTable(t);
    Tcl_Free(t);
}

static Tcl_HashTable *
RectionTable(Tcl_Interp *interp, int create)
{
    Tcl_HashTable *t = (Tcl_HashTable *)
	    Tcl_GetAssocData(interp, "tclAnnotRection", NULL);

    if (t == NULL && create) {
	t = (Tcl_HashTable *) Tcl_Alloc(sizeof(Tcl_HashTable));
	Tcl_InitHashTable(t, TCL_ONE_WORD_KEYS);
	Tcl_SetAssocData(interp, "tclAnnotRection", RectionDelete, t);
    }
    return t;
}

static Tcl_Obj *
TableList(const char *const *table)
{
    Tcl_Obj *l;

    if (table == NULL) {
	return NULL;
    }
    l = Tcl_NewListObj(0, NULL);
    for (; *table != NULL; table++) {
	Tcl_ListObjAppendElement(NULL, l, Tcl_NewStringObj(*table, -1));
    }
    Tcl_IncrRefCount(l);
    return l;
}

static void
SetRection(Tcl_Interp *interp, Command *cmdPtr, Tcl_Obj *preps,
	Tcl_Obj *advs, int any)
{
    Tcl_HashTable *t = RectionTable(interp, 1);
    int isNew;
    Tcl_HashEntry *e = Tcl_CreateHashEntry(t, (char *) cmdPtr, &isNew);
    Rection *r;

    if (!isNew) {
	r = (Rection *) Tcl_GetHashValue(e);
	if (r->preps) {
	    Tcl_DecrRefCount(r->preps);
	}
	if (r->advs) {
	    Tcl_DecrRefCount(r->advs);
	}
	if (r->perPos) {
	    Tcl_DecrRefCount(r->perPos);
	    Tcl_DecrRefCount(r->perNames);
	}
	if (r->restKeys) {
	    Tcl_DecrRefCount(r->restKeys);
	}
	if (r->restValues) {
	    Tcl_DecrRefCount(r->restValues);
	}
    } else {
	r = (Rection *) Tcl_Alloc(sizeof(Rection));
	Tcl_SetHashValue(e, r);
    }
    r->epoch = cmdPtr->cmdEpoch;
    r->any = any;
    r->preps = preps;
    r->advs = advs;
    r->perPos = NULL;
    r->perNames = NULL;
    r->restPos = -1;
    r->restKeys = NULL;
    r->restValues = NULL;
}

int
TclSetCommandAnnotations(Tcl_Interp *interp, Tcl_Command cmd,
	const char *const *prepositions, const char *const *adverbs, int any)
{
    if (cmd == NULL) {
	return TCL_ERROR;
    }
    SetRection(interp, (Command *) cmd, TableList(prepositions),
	    TableList(adverbs), any);
    return TCL_OK;
}

static int
InListN(Tcl_Obj *list, const char *h, Tcl_Size hl)
{
    Tcl_Size n, i, l;
    Tcl_Obj **v;

    if (list == NULL
	    || Tcl_ListObjGetElements(NULL, list, &n, &v) != TCL_OK) {
	return 0;
    }
    for (i = 0; i < n; i++) {
	const char *e = Tcl_GetStringFromObj(v[i], &l);

	if (l == hl && memcmp(e, h, hl) == 0) {
	    return 1;
	}
    }
    return 0;
}



/* Les définisseurs créés après l'interpréteur (TclOO) : reconnus par leur
 * nom, sur le seul chemin d'erreur. */
static int
IsLateDefiner(Tcl_Interp *interp, Command *cmdPtr)
{
    static const char *const names[] = {
	"::oo::define::method", "::oo::objdefine::method",
	"::oo::define::constructor", "::oo::define::forward",
	"::oo::objdefine::forward",
	"::oo::Helpers::next", "::oo::Helpers::nextto",	/* 17 déc. */
	"::testannotation",	/* la commande de test de l'API C (tclTest.c),
				 * qui lit ses options par
				 * Tcl_GetAnnotationFromObj */
	NULL
    };
    Tcl_Obj *fn;
    const char *const *n;
    int found = 0;

    TclNewObj(fn);
    Tcl_GetCommandFullName(interp, (Tcl_Command) cmdPtr, fn);
    for (n = names; *n != NULL && !found; n++) {
	found = (strcmp(Tcl_GetString(fn), *n) == 0);
    }
    Tcl_DecrRefCount(fn);
    return found;
}

/* 14 décembre : le registre des significations (défini plus bas) */
typedef struct {
    const char *sign;
    const char *family;		/* pattern, source, level */
    const char *objType;	/* le Tcl_ObjType de la lecture, ou "" */
    const char *doc;
} MeaningDef;
static const MeaningDef *MeaningFind(const char *core, Tcl_Size cl);
static int MeaningDisabled(Tcl_Interp *interp, const MeaningDef *m);
static Tcl_Obj *MeaningLabel(const char *core, Tcl_Size cl);

/*
 * Avant l'appel (EvalObjvCore) : chaque enveloppe de mot d'objv doit être
 * régie par le verbe — un adverbe sur objv[0], une préposition ailleurs.
 * {--} est admis partout (un mot sans options n'en est trivialement pas une).
 */
/*
 * 17 décembre : la rection par paramètre. Le mot i va à la position i-1 ;
 * au-delà de args, à args. Une procédure typée lit elle-même ses autres
 * têtes (types, étiquettes) : seules les significations enregistrées y sont
 * vérifiées contre le paramètre.
 */
/*
 * 17 décembre (étape 5) : l'arbre des marques. Une déclaration
 * {(<<.(~,eq,%))}f dit les paramètres que la marque << admet sur f ; à
 * l'appel, ils s'écrivent comme ceux d'une marque qualifiée : {<<(%)}x. Sans
 * sous-arbre déclaré, les paramètres sont libres (la commande les lit).
 */
static int
CheckSubMarks(Tcl_Interp *interp, Command *cmdPtr, Tcl_Obj *const objv[],
	Tcl_Size i, Tcl_Obj *name, const char *core, Tcl_Size cl)
{
    Proc *procPtr = TclIsProc(cmdPtr);
    Tcl_Obj *spec, *params, *key, *sub = NULL, *got, *verb;
    Tcl_Size len;
    const char *t;
    Tcl_DictSearch search;
    Tcl_Obj *k, *v;
    int done, rc = TCL_OK;

    if (procPtr == NULL || (spec = (Tcl_Obj *) procPtr->markSpec) == NULL) {
	return TCL_OK;
    }
    t = Tcl_GetStringFromObj(TCL_WORD_HEAD(objv[i]), &len);
    if (HeadParen(t, len) < 0) {
	return TCL_OK;			/* pas de paramètres */
    }
    Tcl_ListObjIndex(NULL, spec, 0, &params);
    key = Tcl_ObjPrintf("%s#sub#%.*s", Tcl_GetString(name), (int) cl, core);
    Tcl_IncrRefCount(key);
    Tcl_DictObjGet(NULL, params, key, &sub);
    Tcl_DecrRefCount(key);
    if (sub == NULL) {
	return TCL_OK;
    }
    got = Tcl_NewDictObj();
    Tcl_IncrRefCount(got);
    if (HeadParams(interp, t, len, got) != TCL_OK) {
	Tcl_DecrRefCount(got);
	return TCL_ERROR;
    }
    verb = TCL_WORD_P(objv[0]) ? TCL_WORD_CONTENT(objv[0]) : objv[0];
    Tcl_DictObjFirst(NULL, got, &search, &k, &v, &done);
    for (; !done && rc == TCL_OK; Tcl_DictObjNext(&search, &k, &v, &done)) {
	if (!InListN(sub, Tcl_GetString(k), (Tcl_Size) strlen(Tcl_GetString(k)))) {
	    Tcl_Obj *m = Tcl_ObjPrintf("annotation {%.*s(%s)} is not accepted by"
		    " argument \"%s\" of \"%s\": {%.*s} admits ", (int) cl, core,
		    Tcl_GetString(k), Tcl_GetString(name), Tcl_GetString(verb),
		    (int) cl, core);

	    AppendChoices(m, NULL, sub);
	    Tcl_SetObjResult(interp, m);
	    Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "ANNOTATION",
		    Tcl_GetString(k), (char *) NULL);
	    rc = TCL_ERROR;
	}
    }
    Tcl_DictObjDone(&search);
    Tcl_DecrRefCount(got);
    return rc;
}

static int
CheckPerPos(Tcl_Interp *interp, Rection *r, Command *cmdPtr,
	Tcl_Obj *const objv[], Tcl_Size i, const char *core, Tcl_Size cl,
	const char *h)
{
    Tcl_Size np, pos = i - 1;
    Tcl_Obj *list, *name, *verb, *m, *lab;

    Tcl_Obj *pairName = NULL;

    Tcl_ListObjLength(NULL, r->perPos, &np);
    if (r->restPos >= 0 && pos >= r->restPos
	    && (r->restKeys != NULL || r->restValues != NULL)) {
	/* 17 déc. : {dict…}args : une clé, puis une valeur */
	int isKey = ((pos - r->restPos) % 2) == 0;

	list = isKey ? r->restKeys : r->restValues;
	Tcl_ListObjIndex(NULL, r->perNames, r->restPos, &name);
	pairName = Tcl_ObjPrintf("%s\" (%s) of \"", Tcl_GetString(name),
		isKey ? "key" : "value");
	Tcl_IncrRefCount(pairName);
	if (InListN(list, core, cl)) {
	    Tcl_DecrRefCount(pairName);
	    return TCL_OK;
	}
	goto refuse;
    }
    if (r->restPos >= 0 && pos > r->restPos) {
	pos = r->restPos;
    }
    if (pos >= np) {
	return TCL_OK;			/* trop d'arguments : la liaison le dira */
    }
    Tcl_ListObjIndex(NULL, r->perPos, pos, &list);
    Tcl_ListObjIndex(NULL, r->perNames, pos, &name);
    if (InListN(list, core, cl)) {
	return CheckSubMarks(interp, cmdPtr, objv, i, name, core, cl);
    }
    if (TclIsProc(cmdPtr) != NULL && TclIsProc(cmdPtr)->typedSig != NULL
	    && MeaningFind(core, cl) == NULL) {
	return TCL_OK;			/* un type, une étiquette : la signature */
    }
  refuse:
    verb = TCL_WORD_P(objv[0]) ? TCL_WORD_CONTENT(objv[0]) : objv[0];
    lab = MeaningLabel(core, cl);
    {
	const char *an = pairName ? Tcl_GetString(pairName)
		: Tcl_GetString(name);
	const char *close = pairName ? "" : "\" of \"";

	if (lab != NULL) {
	    Tcl_IncrRefCount(lab);
	    m = Tcl_ObjPrintf("annotation %s is not accepted by argument \"%s%s"
		    "%s\"", Tcl_GetString(lab), an, close, Tcl_GetString(verb));
	    Tcl_DecrRefCount(lab);
	} else {
	    m = Tcl_ObjPrintf("unknown annotation \"%s\" on argument \"%s%s"
		    "%s\"", h, an, close, Tcl_GetString(verb));
	}
    }
    if (pairName != NULL) {
	Tcl_DecrRefCount(pairName);
    }
    {
	Tcl_Size nl;

	Tcl_ListObjLength(NULL, list, &nl);
	if (nl == 0) {
	    Tcl_AppendToObj(m, ": it accepts none", -1);
	} else {
	    Tcl_AppendToObj(m, ": must be ", -1);
	    AppendChoices(m, NULL, list);
	}
    }
    Tcl_SetObjResult(interp, m);
    Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "ANNOTATION", h, (char *) NULL);
    return TCL_ERROR;
}

/*
 * 17 décembre (étape 3) : une liste fait des données. Une marque d'appel
 * (une signification enregistrée : ~, eq, <, ^…) est refusée par list ; linsert, lreplace (any 3 : la liste en objv[1]) et
 * lappend, lset (any 4 : le nom de la variable) l'acceptent quand la cible
 * est un appel (une valeur command, une tête de type sur la cible). Les
 * autres têtes (types, notes) restent des données.
 */
static int
DataHolderAdmits(Tcl_Interp *interp, int kind, Tcl_Obj *const objv[],
	const char *core, Tcl_Size cl)
{
    Tcl_Obj *target;

    if (MeaningFind(core, cl) == NULL) {
	return 1;			/* un type, une étiquette (un constructeur
					 * d'élément), une note, une option locale :
					 * des données */
    }
    if (kind == 2) {
	return 0;			/* list */
    }
    if (TCL_WORD_P(objv[1])) {
	return 1;			/* linsert {command}$L … : le type décide */
    }
    if (kind == 3) {
	target = objv[1];
    } else {
	target = Tcl_ObjGetVar2(interp, objv[1], NULL, 0);
	if (target == NULL) {
	    return 0;
	}
    }
    return TclTypedIsCommand(target);
}

/*
 * 17 décembre (étape 3) : la même règle pour les commandes de liste compilées
 * en ligne (tclExecute.c : INST_LIST, INST_LIST_CONCAT, INST_LREPLACE4),
 * que la vérification avant l'appel ne voit pas (list … {*}$args). Le
 * bytecode n'appelle ceci que si un élément est une enveloppe de mot.
 */
int
TclDataMarkCheck(Tcl_Interp *interp, const char *verb, Tcl_Size n,
	Tcl_Obj *const v[], Tcl_Obj *target)
{
    Tcl_Size i;

    for (i = 0; i < n; i++) {
	const char *core;
	Tcl_Size cl;
	const MeaningDef *md;

	if (!TCL_WORD_P(v[i])) {
	    continue;
	}
	core = TclWordHeadCore(TCL_WORD_HEAD(v[i]), &cl);
	md = MeaningFind(core, cl);
	if (md == NULL) {
	    continue;
	}
	if (target != NULL && TclTypedIsCommand(target)) {
	    return TCL_OK;		/* la cible est un appel */
	}
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("annotation {%s} (%s) is not"
		" accepted by \"%s\": a list holds data; to build a call, use"
		" call", md->sign, md->doc, verb));
	Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "ANNOTATION", md->sign,
		(char *) NULL);
	return TCL_ERROR;
    }
    return TCL_OK;
}

/*
 * 17 décembre : la marque du mot qu'a reçu le paramètre NOM de la procédure
 * courante, lue dans les mots de l'appel. Un paramètre typé reçoit la
 * valeur convertie (sans sa marque) : sa marque est dans le mot d'origine.
 * NULL : aucune (ou pas un paramètre à position fixe).
 */
static Tcl_Obj *ProcParamNames(Proc *procPtr);

static Tcl_Obj *
ParamMarkFromFrame(Tcl_Interp *interp, Tcl_Obj *nameObj)
{
    CallFrame *f = ((Interp *) interp)->varFramePtr;
    Proc *procPtr;
    Tcl_Obj *names, **nv, *h = NULL;
    Tcl_Size n, k, skip;

    if (f == NULL || !(f->isProcCallFrame & FRAME_IS_PROC)
	    || (procPtr = f->procPtr) == NULL || procPtr->markSpec == NULL) {
	return NULL;
    }
    /* les mots du nom : proc 1 ; méthode (obj m, my m), lambda (apply L) 2 */
    skip = (f->isProcCallFrame & (FRAME_IS_METHOD | FRAME_IS_LAMBDA)) ? 2 : 1;
    names = ProcParamNames(procPtr);
    if (names == NULL) {
	return NULL;
    }
    Tcl_ListObjGetElements(NULL, names, &n, &nv);
    for (k = 0; k < n; k++) {
	if (strcmp(Tcl_GetString(nv[k]), Tcl_GetString(nameObj)) == 0) {
	    break;
	}
    }
    if (k < n && strcmp(Tcl_GetString(nv[k]), "args") != 0
	    && k + skip < f->objc && TCL_WORD_P(f->objv[k + skip])) {
	h = TCL_WORD_HEAD(f->objv[k + skip]);
    }
    Tcl_DecrRefCount(names);
    return h;
}

/*
 * 17 décembre : les marques déclarées par une procédure (TIP 1).
 *
 *   proc p {{{string}(~,eq,==)}motif; {list}args} {…}	(typée)
 *   proc p {{(~,eq,==)}motif args} {…}			(non typée)
 *   proc {(-vite)}p … ; proc {{int}(-vite)}p …		(les adverbes)
 *
 * TclMarksStrip (TclCreateTypedProc, avant la signature) retire les
 * parenthèses des déclarations ({{T}(m)}nom → {T}nom, {(m)}nom → nom) et
 * garde, en attente, les marques de chaque paramètre et les adverbes du nom
 * (ses notes qui commencent par -). TclMarksApply (proc, une fois la
 * commande créée) en fait la rection : l'union avant l'appel, puis chaque
 * mot contre son paramètre. Une marque peut être un arbre (<<.(~,eq,%)) :
 * pour l'instant, seul son premier signe compte.
 */

#define MARKS_PENDING "tclMarksPending"

static void
MarksPendingDelete(void *cd, TCL_UNUSED(Tcl_Interp *))
{
    Tcl_DecrRefCount((Tcl_Obj *) cd);
}

static void
MarksPendingSet(Tcl_Interp *interp, Tcl_Obj *spec)
{
    if (spec == NULL) {
	Tcl_DeleteAssocData(interp, MARKS_PENDING);
	return;
    }
    Tcl_IncrRefCount(spec);
    Tcl_SetAssocData(interp, MARKS_PENDING, MarksPendingDelete, spec);
}

/* "~, eq ,<<.(~,%)" : les signes de premier niveau ; *okPtr à 0 si la
 * liste est mal formée (parenthèses). */

/* subs (un dict, ou NULL) reçoit, pour chaque item « signe.(…) », la
 * liste de ses sous-marques (un niveau). */
static Tcl_Obj *
MarksSplitSub(const char *t, Tcl_Size len, int *okPtr, Tcl_Obj *subs)
{
    Tcl_Obj *l = Tcl_NewListObj(0, NULL);
    Tcl_Size i = 0, start = 0;
    int depth = 0;

    *okPtr = 1;
    for (i = 0; i <= len; i++) {
	char c = (i < len) ? t[i] : ',';

	if (c == '(') {
	    depth++;
	} else if (c == ')') {
	    if (--depth < 0) {
		*okPtr = 0;
	    }
	} else if (c == ',' && depth == 0) {
	    Tcl_Size a = start, b = i, k;

	    while (a < b && isspace(UCHAR(t[a]))) {
		a++;
	    }
	    while (b > a && isspace(UCHAR(t[b - 1]))) {
		b--;
	    }
	    for (k = a; k < b && !(t[k] == '.' && k + 1 < b
		    && t[k + 1] == '('); k++) {
	    }
	    if (k > a) {
		Tcl_ListObjAppendElement(NULL, l,
			Tcl_NewStringObj(t + a, k - a));
		if (subs != NULL && k < b && t[b - 1] == ')') {
		    int ok2;
		    Tcl_Obj *sub = MarksSplitSub(t + k + 2, b - k - 3, &ok2,
			    NULL);

		    if (!ok2) {
			*okPtr = 0;
		    }
		    Tcl_DictObjPut(NULL, subs, Tcl_NewStringObj(t + a, k - a),
			    sub);
		}
	    } else if (b > a) {
		*okPtr = 0;
	    }
	    start = i + 1;
	}
    }
    if (depth != 0) {
	*okPtr = 0;
    }
    return l;
}

/* L'indice de la parenthèse ou accolade qui ferme celle de t[i], ou -1. */
static Tcl_Size
MarksClose(const char *t, Tcl_Size len, Tcl_Size i)
{
    char o = t[i], c = (o == '(') ? ')' : '}';
    int depth = 0;

    for (; i < len; i++) {
	if (t[i] == o) {
	    depth++;
	} else if (t[i] == c && --depth == 0) {
	    return i;
	}
    }
    return -1;
}

int
TclMarksStrip(
    Tcl_Interp *interp,
    Tcl_Obj *nameObj,		/* le nom écrit, ou NULL */
    Tcl_Obj **argsObjPtr)	/* les arguments : remplacés s'ils changent
				 * (la nouvelle valeur a une référence, l'ancienne
				 * en perd une) */
{
    Tcl_Obj *args = *argsObjPtr, *clean, *params, *advs, *spec;
    Tcl_Size len, i;
    const char *t = Tcl_GetStringFromObj(args, &len);
    int any = 0, atStart = 1, depth = 0;

    MarksPendingSet(interp, NULL);
    params = Tcl_NewDictObj();
    advs = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(params);
    Tcl_IncrRefCount(advs);

    /* les adverbes : les notes du nom qui commencent par - */
    if (nameObj != NULL && TclIsAnnotated(nameObj)) {
	Tcl_Obj *leaves = TclNoteLeaves(nameObj), **lv;
	Tcl_Size n, k;

	Tcl_IncrRefCount(leaves);
	Tcl_ListObjGetElements(NULL, leaves, &n, &lv);
	for (k = 0; k < n; k++) {
	    Tcl_Obj *path, *key;
	    Tcl_Size pn;

	    Tcl_ListObjIndex(NULL, lv[k], 0, &path);
	    if (path == NULL || Tcl_ListObjLength(NULL, path, &pn) != TCL_OK
		    || pn != 1) {
		continue;
	    }
	    Tcl_ListObjIndex(NULL, path, 0, &key);
	    if (Tcl_GetString(key)[0] == '-') {
		Tcl_ListObjAppendElement(NULL, advs, key);
		any = 1;
	    }
	}
	Tcl_DecrRefCount(leaves);
    }

    /* les paramètres : {{T}(m)}nom, {(m)}nom, au premier niveau */
    clean = Tcl_NewObj();
    Tcl_IncrRefCount(clean);
    for (i = 0; i < len; ) {
	char c = t[i];

	if (depth == 0 && atStart && c == '{' && i + 1 < len
		&& (t[i + 1] == '(' || t[i + 1] == '{')) {
	    Tcl_Size typeA = -1, typeB = -1, pa, pb, endHead, n0;
	    int ok;

	    if (t[i + 1] == '{') {
		typeA = i + 1;
		typeB = MarksClose(t, len, typeA);
		if (typeB < 0 || typeB + 1 >= len || t[typeB + 1] != '(') {
		    goto plain;
		}
		pa = typeB + 1;
	    } else {
		pa = i + 1;
	    }
	    pb = MarksClose(t, len, pa);
	    if (pb < 0 || pb + 1 >= len || t[pb + 1] != '}') {
		goto plain;
	    }
	    endHead = pb + 2;
	    for (n0 = endHead; n0 < len && !isspace(UCHAR(t[n0]))
		    && t[n0] != ';' && t[n0] != '{' && t[n0] != '}'; n0++) {
	    }
	    {
		Tcl_Obj *subs = Tcl_NewDictObj();
		Tcl_Obj *marks, *kv;
		Tcl_Size nl = n0 - endHead;
		const char *nm = t + endHead;

		Tcl_IncrRefCount(subs);
		marks = MarksSplitSub(t + pa + 1, pb - pa - 1, &ok, subs);

		if (!ok || nl == 0) {
		    Tcl_DecrRefCount(marks);
		    Tcl_DecrRefCount(subs);
		    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			    "bad mark declaration \"%.*s\"", (int)(n0 - i),
			    t + i));
		    Tcl_SetErrorCode(interp, "TCL", "VALUE", "MARKS",
			    (char *) NULL);
		    Tcl_DecrRefCount(clean);
		    Tcl_DecrRefCount(params);
		    Tcl_DecrRefCount(advs);
		    return TCL_ERROR;
		}
		/* le nom du paramètre, sans le suffixe variadique */
		if (nl > 3 && strncmp(nm + nl - 3, "...", 3) == 0) {
		    nl -= 3;
		}
		/* 17 déc. : keys.(…), values.(…) : les marques des clés et
		 * des valeurs d'un {dict…}args (nom#keys, nom#values) ; la
		 * liste du paramètre est leur union avec les autres */
		{
		    Tcl_Obj *flat = Tcl_NewListObj(0, NULL), **mv;
		    Tcl_Size mn, j;
		    int split = 0;

		    Tcl_ListObjGetElements(NULL, marks, &mn, &mv);
		    for (j = 0; j < mn; j++) {
			const char *mk = Tcl_GetString(mv[j]);

			kv = NULL;
			Tcl_DictObjGet(NULL, subs, mv[j], &kv);
			if (kv != NULL && (strcmp(mk, "keys") == 0
				|| strcmp(mk, "values") == 0)) {
			    Tcl_DictObjPut(NULL, params, Tcl_ObjPrintf(
				    "%.*s#%s", (int) nl, nm, mk), kv);
			    Tcl_ListObjAppendList(NULL, flat, kv);
			    split = 1;
			} else {
			    Tcl_ListObjAppendElement(NULL, flat, mv[j]);
			    if (kv != NULL) {
				/* 17 déc. (étape 5) : <<.(~,eq,%) : les
				 * paramètres admis de la marque << */
				Tcl_DictObjPut(NULL, params, Tcl_ObjPrintf(
					"%.*s#sub#%s", (int) nl, nm, mk), kv);
			    }
			}
		    }
		    if (split) {
			Tcl_DecrRefCount(marks);
			marks = flat;
		    } else {
			Tcl_DecrRefCount(flat);
		    }
		}
		Tcl_DecrRefCount(subs);
		Tcl_DictObjPut(NULL, params, Tcl_NewStringObj(nm, nl), marks);
		any = 1;
	    }
	    if (typeA >= 0) {
		Tcl_AppendToObj(clean, t + typeA, typeB - typeA + 1);
	    }
	    i = endHead;
	    atStart = 0;
	    continue;
	}
      plain:
	if (c == '{') {
	    depth++;
	} else if (c == '}') {
	    depth--;
	}
	atStart = (depth == 0 && (isspace(UCHAR(c)) || c == ';'));
	Tcl_AppendToObj(clean, t + i, 1);
	i++;
    }
    if (!any) {
	Tcl_DecrRefCount(clean);
	Tcl_DecrRefCount(params);
	Tcl_DecrRefCount(advs);
	return TCL_OK;
    }
    spec = Tcl_NewListObj(0, NULL);
    Tcl_ListObjAppendElement(NULL, spec, params);
    Tcl_ListObjAppendElement(NULL, spec, advs);
    Tcl_DecrRefCount(params);
    Tcl_DecrRefCount(advs);
    MarksPendingSet(interp, spec);
    Tcl_DecrRefCount(args);
    *argsObjPtr = clean;		/* sa référence passe à l'appelant */
    return TCL_OK;
}

void *
TclMarksTake(Tcl_Interp *interp)
{
    Tcl_Obj *spec = (Tcl_Obj *) Tcl_GetAssocData(interp, MARKS_PENDING, NULL);

    if (spec != NULL) {
	Tcl_IncrRefCount(spec);
	MarksPendingSet(interp, NULL);
    }
    return spec;
}

void *
TclMarksRetain(void *spec)
{
    if (spec != NULL) {
	Tcl_IncrRefCount((Tcl_Obj *) spec);
    }
    return spec;
}

void
TclMarksRelease(void *spec)
{
    if (spec != NULL) {
	Tcl_DecrRefCount((Tcl_Obj *) spec);
    }
}

/* Les noms des paramètres d'une procédure, dans l'ordre (compté). */
static Tcl_Obj *
ProcParamNames(Proc *procPtr)
{
    Tcl_Obj *names;

    if (procPtr->typedSig != NULL) {
	names = TclTypedSigArgNames(procPtr->typedSig);
    } else {
	CompiledLocal *lp = procPtr->firstLocalPtr;
	Tcl_Size k;

	names = Tcl_NewListObj(0, NULL);
	for (k = 0; lp != NULL && k < procPtr->numArgs; k++, lp = lp->nextPtr) {
	    Tcl_ListObjAppendElement(NULL, names,
		    Tcl_NewStringObj(lp->name, -1));
	}
    }
    if (names != NULL) {
	Tcl_IncrRefCount(names);
    }
    return names;
}

/*
 * À la liaison d'une procédure atteinte par une méthode, une lambda ou un
 * ensemble (la vérification avant l'appel portait sur l'objet ou sur apply) :
 * chaque mot marqué contre son paramètre ; sans déclaration, une marque est
 * refusée (une procédure typée lit elle-même ses têtes).
 */
int
TclMarksCheckBinding(Tcl_Interp *interp, void *pv, Tcl_Size objc,
	Tcl_Obj *const objv[], Tcl_Size skip)
{
    Proc *procPtr = (Proc *) pv;
    Tcl_Obj *spec = (Tcl_Obj *) procPtr->markSpec, *params = NULL;
    Tcl_Obj *names = NULL, *who;
    Tcl_Size i, n = 0, restPos = -1;
    int rc = TCL_OK, simple = 1;

    for (i = skip; i < objc; i++) {
	if (TCL_WORD_P(objv[i]) && !HeadCoreIs(TCL_WORD_HEAD(objv[i]), "--")) {
	    break;
	}
    }
    if (i == objc) {
	return TCL_OK;			/* aucun mot marqué */
    }
    if (spec == NULL && procPtr->typedSig != NULL) {
	return TCL_OK;			/* la signature typée lit ses têtes */
    }
    who = objv[skip - 1];
    if (TCL_WORD_P(who)) {
	who = TCL_WORD_CONTENT(who);
    }
    if (((Interp *) interp)->varFramePtr != NULL
	    && (((Interp *) interp)->varFramePtr->isProcCallFrame
	    & FRAME_IS_LAMBDA)) {
	who = NULL;			/* une lambda : « the lambda » */
    }
    if (spec != NULL) {
	Tcl_Obj **nv;

	Tcl_ListObjIndex(NULL, spec, 0, &params);
	names = ProcParamNames(procPtr);
	if (names == NULL) {
	    return TCL_OK;
	}
	Tcl_ListObjGetElements(NULL, names, &n, &nv);
	for (i = 0; i < n; i++) {
	    if (Tcl_GetString(nv[i])[0] == '-') {
		simple = 0;
	    }
	    if (strcmp(Tcl_GetString(nv[i]), "args") == 0) {
		restPos = i;
	    }
	}
    }
    for (i = skip; i < objc && rc == TCL_OK; i++) {
	Tcl_Obj *o = objv[i], *marks = NULL, *name = NULL;
	const char *core, *h;
	Tcl_Size cl, pos = i - skip;

	if (!TCL_WORD_P(o) || HeadCoreIs(TCL_WORD_HEAD(o), "--")) {
	    continue;
	}
	h = Tcl_GetString(TCL_WORD_HEAD(o));
	core = TclWordHeadCore(TCL_WORD_HEAD(o), &cl);
	if (spec != NULL && simple) {
	    if (restPos >= 0 && pos > restPos) {
		pos = restPos;
	    }
	    if (pos < n) {
		Tcl_ListObjIndex(NULL, names, pos, &name);
		Tcl_DictObjGet(NULL, params, name, &marks);
	    }
	} else if (spec != NULL) {
	    /* une signature à options : l'union */
	    Tcl_DictSearch search;
	    Tcl_Obj *key, *value;
	    int done;

	    marks = Tcl_NewListObj(0, NULL);
	    Tcl_IncrRefCount(marks);
	    Tcl_DictObjFirst(NULL, params, &search, &key, &value, &done);
	    for (; !done; Tcl_DictObjNext(&search, &key, &value, &done)) {
		Tcl_ListObjAppendList(NULL, marks, value);
	    }
	    Tcl_DictObjDone(&search);
	}
	if ((marks != NULL && InListN(marks, core, cl))
		|| (procPtr->typedSig != NULL && MeaningFind(core, cl) == NULL)) {
	    /* admise ; ou un type, une étiquette : la signature les lit */
	} else {
	    Tcl_Obj *lab = MeaningLabel(core, cl), *m;
	    Tcl_Size nl = 0;

	    if (lab != NULL) {
		Tcl_IncrRefCount(lab);
		m = Tcl_ObjPrintf("annotation %s is not accepted by ",
			Tcl_GetString(lab));
		Tcl_DecrRefCount(lab);
	    } else {
		m = Tcl_ObjPrintf("unknown annotation \"%s\" on ", h);
	    }
	    if (name != NULL) {
		Tcl_AppendPrintfToObj(m, "argument \"%s\" of ",
			Tcl_GetString(name));
	    }
	    if (who != NULL) {
		Tcl_AppendPrintfToObj(m, "\"%s\"", Tcl_GetString(who));
	    } else {
		Tcl_AppendToObj(m, "the lambda", -1);
	    }
	    if (marks != NULL) {
		Tcl_ListObjLength(NULL, marks, &nl);
	    }
	    if (nl == 0) {
		Tcl_AppendToObj(m, ": it accepts none", -1);
	    } else {
		Tcl_AppendToObj(m, ": must be ", -1);
		AppendChoices(m, NULL, marks);
	    }
	    Tcl_SetObjResult(interp, m);
	    Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "ANNOTATION", h,
		    (char *) NULL);
	    rc = TCL_ERROR;
	}
	if (marks != NULL && !(spec != NULL && simple)) {
	    Tcl_DecrRefCount(marks);
	}
    }
    if (names != NULL) {
	Tcl_DecrRefCount(names);
    }
    return rc;
}

void
TclMarksApply(Tcl_Interp *interp, Tcl_Command cmd)
{
    Proc *procPtr0 = TclIsProc((Command *) cmd);
    Tcl_Obj *spec = procPtr0 ? (Tcl_Obj *) procPtr0->markSpec : NULL;
    Tcl_Obj *params, *advs, *names = NULL, *perPos, *perNames, *preps;
    Proc *procPtr;
    Tcl_Size n, k, restPos = -1;
    int simple = 1;
    Command *cmdPtr = (Command *) cmd;

    if (spec == NULL || cmd == NULL) {
	return;
    }
    Tcl_IncrRefCount(spec);
    Tcl_ListObjIndex(NULL, spec, 0, &params);
    Tcl_ListObjIndex(NULL, spec, 1, &advs);
    procPtr = TclIsProc(cmdPtr);

    /* les noms des positions */
    if (procPtr != NULL) {
	names = ProcParamNames(procPtr);
    }

    /* l'union, pour la vérification avant l'appel */
    preps = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(preps);
    {
	Tcl_DictSearch search;
	Tcl_Obj *key, *value;
	int done;

	Tcl_DictObjFirst(NULL, params, &search, &key, &value, &done);
	for (; !done; Tcl_DictObjNext(&search, &key, &value, &done)) {
	    Tcl_Obj **mv;
	    Tcl_Size mn, j;

	    Tcl_ListObjGetElements(NULL, value, &mn, &mv);
	    for (j = 0; j < mn; j++) {
		if (!InListN(preps, Tcl_GetString(mv[j]),
			(Tcl_Size) strlen(Tcl_GetString(mv[j])))) {
		    Tcl_ListObjAppendElement(NULL, preps, mv[j]);
		}
	    }
	}
	Tcl_DictObjDone(&search);
    }
    Tcl_IncrRefCount(advs);
    SetRection(interp, cmdPtr, preps, advs, 0);

    /* par position, si chaque position est un paramètre simple */
    perPos = Tcl_NewListObj(0, NULL);
    perNames = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(perPos);
    Tcl_IncrRefCount(perNames);
    if (names == NULL) {
	simple = 0;
    } else {
	Tcl_Obj **nv;

	Tcl_ListObjGetElements(NULL, names, &n, &nv);
	for (k = 0; k < n && simple; k++) {
	    const char *nm = Tcl_GetString(nv[k]);
	    Tcl_Obj *marks = NULL;

	    if (nm[0] == '-') {
		simple = 0;		/* une option : pas de position fixe */
		break;
	    }
	    if (strcmp(nm, "args") == 0) {
		if (k != n - 1) {
		    simple = 0;
		    break;
		}
		restPos = k;
	    }
	    Tcl_DictObjGet(NULL, params, nv[k], &marks);
	    Tcl_ListObjAppendElement(NULL, perPos,
		    marks ? marks : Tcl_NewListObj(0, NULL));
	    Tcl_ListObjAppendElement(NULL, perNames, nv[k]);
	}
    }
    if (simple) {
	Tcl_HashEntry *e = Tcl_FindHashEntry(RectionTable(interp, 1),
		(char *) cmdPtr);
	Rection *r = (Rection *) Tcl_GetHashValue(e);

	r->perPos = perPos;
	r->perNames = perNames;
	r->restPos = restPos;
	if (restPos >= 0) {
	    Tcl_Obj *kk = NULL, *vv = NULL, *key;

	    key = Tcl_NewStringObj("args#keys", -1);
	    Tcl_IncrRefCount(key);
	    Tcl_DictObjGet(NULL, params, key, &kk);
	    Tcl_DecrRefCount(key);
	    key = Tcl_NewStringObj("args#values", -1);
	    Tcl_IncrRefCount(key);
	    Tcl_DictObjGet(NULL, params, key, &vv);
	    Tcl_DecrRefCount(key);
	    if (kk != NULL || vv != NULL) {
		r->restKeys = kk ? kk : Tcl_NewObj();
		r->restValues = vv ? vv : Tcl_NewObj();
		Tcl_IncrRefCount(r->restKeys);
		Tcl_IncrRefCount(r->restValues);
	    }
	}
    } else {
	Tcl_DecrRefCount(perPos);
	Tcl_DecrRefCount(perNames);
    }
    if (names != NULL) {
	Tcl_DecrRefCount(names);
    }
    Tcl_DecrRefCount(spec);
}

int
TclAnnotCheckRection(Tcl_Interp *interp, void *cmd, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Command *cmdPtr = (Command *) cmd;
    Rection *r = NULL;
    int looked = 0;
    Tcl_Size i;

    for (i = 0; i < objc; i++) {
	Tcl_Obj *o = objv[i];
	const char *h, *core;
	Tcl_Size cl;

	if (!TCL_WORD_P(o)) {
	    continue;
	}
	if (TCL_WORD_FRESH(o)) {
	    TCL_WORD_UNFRESH(o);
	}
	h = Tcl_GetString(TCL_WORD_HEAD(o));
	if (i > 0 && HeadCoreIs(TCL_WORD_HEAD(o), "--")) {
	    continue;
	}
	/* une tête qualifiée : le verbe régit son noyau ; ses paramètres,
	 * c'est la commande qui les lit (comme une option) */
	core = TclWordHeadCore(TCL_WORD_HEAD(o), &cl);
	if (!looked) {
	    Tcl_HashTable *t = RectionTable(interp, 0);
	    Tcl_HashEntry *e = t ? Tcl_FindHashEntry(t, (char *) cmdPtr) : NULL;

	    looked = 1;
	    if (e != NULL) {
		r = (Rection *) Tcl_GetHashValue(e);
		if (r->epoch != cmdPtr->cmdEpoch) {
		    r = NULL;
		}
	    }
	}
	{
	    /* 14 déc. : une signification désactivée est refusée partout */
	    const MeaningDef *md = MeaningFind(core, cl);

	    if (md != NULL && MeaningDisabled(interp, md)) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf(
			"annotation {%s} (%s) is disabled in this interpreter",
			md->sign, md->doc));
		Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "ANNOTATION",
			md->sign, (char *) NULL);
		return TCL_ERROR;
	    }
	}
	if (r != NULL && r->perPos != NULL && i > 0) {
	    /* 17 déc. : chaque mot contre son paramètre */
	    int rc = CheckPerPos(interp, r, cmdPtr, objv, i, core, cl, h);

	    if (rc == TCL_OK) {
		continue;
	    }
	    return TCL_ERROR;
	}
	if (r != NULL && r->any >= 2 && i > 0) {
	    /* 17 déc. (étape 3) : les commandes de liste font des données */
	    if (DataHolderAdmits(interp, r->any, objv, core, cl)) {
		continue;
	    }
	    {
		Tcl_Obj *verb = TCL_WORD_P(objv[0]) ? TCL_WORD_CONTENT(objv[0])
			: objv[0], *lab = MeaningLabel(core, cl), *m;

		if (lab != NULL) {
		    Tcl_IncrRefCount(lab);
		    m = Tcl_ObjPrintf("annotation %s is not accepted by \"%s\"",
			    Tcl_GetString(lab), Tcl_GetString(verb));
		    Tcl_DecrRefCount(lab);
		} else {
		    m = Tcl_ObjPrintf("annotation \"%s\" is not accepted by"
			    " \"%s\"", h, Tcl_GetString(verb));
		}
		Tcl_AppendToObj(m, ": a list holds data; to build a call, use"
			" call", -1);
		Tcl_SetObjResult(interp, m);
		Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "ANNOTATION", h,
			(char *) NULL);
		return TCL_ERROR;
	    }
	}
	if (r != NULL && (r->any
		|| InListN(i == 0 ? r->advs : r->preps, core, cl))) {
	    continue;
	} else if (r == NULL && i > 0 && TclIsProc(cmdPtr) != NULL
		&& TclIsProc(cmdPtr)->typedSig != NULL) {
	    continue;			/* procédure typée : sa signature lit */
	} else if (r == NULL && i > 0 && IsLateDefiner(interp, cmdPtr)) {
	    continue;
	} else if (r == NULL && i > 0
		&& (cmdPtr->objProc == TclOOPublicObjectCmd
		|| cmdPtr->objProc == TclOOPrivateObjectCmd)) {
	    continue;			/* 17 déc. : la méthode vérifie à la
					 * liaison (TclMarksCheckBinding) */
	} else {
	    Tcl_Obj *verb = TCL_WORD_P(objv[0]) ? TCL_WORD_CONTENT(objv[0])
		    : objv[0];
	    Tcl_Obj *list = (r == NULL) ? NULL : (i == 0 ? r->advs : r->preps);
	    Tcl_Size nl = 0;
	    Tcl_Obj *m;

	    if (list != NULL) {
		Tcl_ListObjLength(NULL, list, &nl);
	    }
	    {
		/* 14 déc. : une signification enregistrée se nomme */
		Tcl_Obj *lab = (i > 0) ? MeaningLabel(core, cl) : NULL;

		if (lab != NULL) {
		    Tcl_IncrRefCount(lab);
		    m = Tcl_ObjPrintf("annotation %s is not accepted by \"%s\"",
			    Tcl_GetString(lab), Tcl_GetString(verb));
		    Tcl_DecrRefCount(lab);
		    if (nl > 0) {
			Tcl_AppendToObj(m, ": must be ", -1);
			AppendChoices(m, NULL, list);
		    }
		    Tcl_SetObjResult(interp, m);
		    Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "ANNOTATION", h,
			    (char *) NULL);
		    return TCL_ERROR;
		}
	    }
	    m = Tcl_ObjPrintf("unknown %s \"%s\": ",
		    i == 0 ? "adverb" : "annotation", h);
	    if (nl == 0) {
		Tcl_AppendPrintfToObj(m, "\"%s\" accepts none",
			Tcl_GetString(verb));
	    } else {
		Tcl_AppendToObj(m, "must be ", -1);
		AppendChoices(m, NULL, list);
	    }
	    Tcl_SetObjResult(interp, m);
	    Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "ANNOTATION", h,
		    (char *) NULL);
	    return TCL_ERROR;
	}
    }
    return TCL_OK;
}

/* --------------------------------------------------------------------
 * 14 décembre : le registre des significations (TIP 1 § 2 bis). Une tête
 * « globale » (même sens dans toutes les commandes) est traitée par la
 * commande qui reçoit le mot ; l'interpréteur enregistre ce qu'elle veut
 * dire : un signe, une famille, le type d'objet vers lequel le mot est lu,
 * un texte pour les messages. Une commande y adhère par sa rection ; un
 * signe désactivé (annot meaning disable) est refusé partout.
 * -------------------------------------------------------------------- */


static const MeaningDef builtinMeanings[] = {
    {"~",    "pattern", "regexp",         "regular expression"},
    {"glob", "pattern", "",               "glob pattern"},
    {"%",    "pattern", "",               "glob pattern"},	/* 17 déc. */
    {"eq",   "pattern", "string",         "exact string"},
    {"==",   "pattern", "int, double",    "number"},
    {"<",    "source",  "path",           "file name"},
    {"<@",   "source",  "channel",        "channel"},
    {"<<",   "source",  "",               "data"},
    {">",    "destination", "path",       "file name, overwritten"},
    {">>",   "destination", "path",       "file name, appended"},
    {">@",   "destination", "channel",    "channel"},
    {"^",    "level",   "levelReference", "stack level"},
    {NULL, NULL, NULL, NULL}
};

/* Les signes de la famille des motifs, dans l'ordre de TclMeaningMatch. */
const char *const TclPatternSigns[] = {"~", "glob", "eq", "==", "%", NULL};

#define MEANING_KEY "tclAnnotMeanings"

static void
MeaningsDelete(void *cd, TCL_UNUSED(Tcl_Interp *))
{
    Tcl_HashTable *t = (Tcl_HashTable *) cd;

    Tcl_DeleteHashTable(t);
    Tcl_Free(t);
}

/* La table des signes désactivés de l'interpréteur (créée au besoin). */
static Tcl_HashTable *
MeaningsDisabled(Tcl_Interp *interp, int create)
{
    Tcl_HashTable *t = (Tcl_HashTable *) Tcl_GetAssocData(interp,
	    MEANING_KEY, NULL);

    if (t == NULL && create) {
	t = (Tcl_HashTable *) Tcl_Alloc(sizeof(Tcl_HashTable));
	Tcl_InitHashTable(t, TCL_STRING_KEYS);
	Tcl_SetAssocData(interp, MEANING_KEY, MeaningsDelete, t);
    }
    return t;
}

static const MeaningDef *
MeaningFind(const char *core, Tcl_Size cl)
{
    const MeaningDef *m;

    for (m = builtinMeanings; m->sign != NULL; m++) {
	if ((Tcl_Size) strlen(m->sign) == cl && memcmp(m->sign, core, cl) == 0) {
	    return m;
	}
    }
    return NULL;
}

static int
MeaningDisabled(Tcl_Interp *interp, const MeaningDef *m)
{
    Tcl_HashTable *t = MeaningsDisabled(interp, 0);

    return t != NULL && Tcl_FindHashEntry(t, m->sign) != NULL;
}

/*
 * Le texte d'une signification enregistrée pour les messages, ou NULL :
 * « {~} (regular expression) ».
 */
static Tcl_Obj *
MeaningLabel(const char *core, Tcl_Size cl)
{
    const MeaningDef *m = MeaningFind(core, cl);

    return m ? Tcl_ObjPrintf("{%s} (%s)", m->sign, m->doc) : NULL;
}

/*
 * Comparer une chaîne à un motif selon une signification de la famille des
 * motifs (sign : un élément de TclPatternSigns). *matchPtr : 1 ou 0.
 */
int
TclMeaningMatch(
    Tcl_Interp *interp,
    const char *sign,
    int noCase,
    Tcl_Obj *patObj,
    Tcl_Obj *strObj,
    int *matchPtr)
{
    if (TCL_WORD_P(patObj)) {
	patObj = TCL_WORD_CONTENT(patObj);
    }
    if (strcmp(sign, "~") == 0) {
	Tcl_RegExp re = Tcl_GetRegExpFromObj(interp, patObj,
		TCL_REG_ADVANCED | (noCase ? TCL_REG_NOCASE : 0));
	int r;

	if (re == NULL) {
	    return TCL_ERROR;
	}
	r = Tcl_RegExpExecObj(interp, re, strObj, 0, 0, 0);
	if (r < 0) {
	    return TCL_ERROR;
	}
	*matchPtr = r;
    } else if (strcmp(sign, "glob") == 0 || strcmp(sign, "%") == 0) {
	*matchPtr = Tcl_StringCaseMatch(Tcl_GetString(strObj),
		Tcl_GetString(patObj), noCase);
    } else if (strcmp(sign, "eq") == 0) {
	Tcl_Size la, lb;
	const char *a = Tcl_GetStringFromObj(strObj, &la);
	const char *b = Tcl_GetStringFromObj(patObj, &lb);

	*matchPtr = noCase ? (Tcl_UtfNcasecmp(a, b, Tcl_NumUtfChars(a, la))
		== 0 && Tcl_NumUtfChars(a, la) == Tcl_NumUtfChars(b, lb))
		: (la == lb && memcmp(a, b, la) == 0);
    } else if (strcmp(sign, "==") == 0) {
	double x, y;

	if (Tcl_GetDoubleFromObj(interp, patObj, &y) != TCL_OK) {
	    return TCL_ERROR;		/* le motif doit être un nombre */
	}
	*matchPtr = (Tcl_GetDoubleFromObj(NULL, strObj, &x) == TCL_OK
		&& x == y);
    } else {
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "\"%s\" is not a pattern meaning", sign));
	}
	return TCL_ERROR;
    }
    return TCL_OK;
}

/*
 * annot meaning		les signes enregistrés
 * annot meaning SIGNE		sa description : family, objtype, doc, enabled
 * annot meaning disable|enable SIGNE ?ENFANT?
 *				le retirer de l'interpréteur, ou d'un enfant
 *				(refusé partout), ou le rendre ; pas depuis un
 *				interpréteur sûr : c'est son maître qui règle
 * annot match ?-nocase? NOM CHAINE
 *				pour une procédure : compare CHAINE au motif
 *				rangé dans NOM, selon sa tête (~, glob, eq, ==),
 *				glob s'il n'en a pas
 */
static int
AnnotMeaningCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    const MeaningDef *m;

    if (objc == 2) {
	Tcl_Obj *l = Tcl_NewListObj(0, NULL);

	for (m = builtinMeanings; m->sign != NULL; m++) {
	    Tcl_ListObjAppendElement(NULL, l, Tcl_NewStringObj(m->sign, -1));
	}
	Tcl_SetObjResult(interp, l);
	return TCL_OK;
    }
    if (objc == 3) {
	Tcl_Obj *d;
	const char *sg = Tcl_GetString(objv[2]);

	m = MeaningFind(sg, (Tcl_Size) strlen(sg));
	if (m == NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "no meaning registered for {%s}", sg));
	    return TCL_ERROR;
	}
	d = Tcl_NewDictObj();
	Tcl_DictObjPut(NULL, d, Tcl_NewStringObj("family", -1),
		Tcl_NewStringObj(m->family, -1));
	Tcl_DictObjPut(NULL, d, Tcl_NewStringObj("objtype", -1),
		Tcl_NewStringObj(m->objType, -1));
	Tcl_DictObjPut(NULL, d, Tcl_NewStringObj("doc", -1),
		Tcl_NewStringObj(m->doc, -1));
	Tcl_DictObjPut(NULL, d, Tcl_NewStringObj("enabled", -1),
		Tcl_NewBooleanObj(!MeaningDisabled(interp, m)));
	Tcl_SetObjResult(interp, d);
	return TCL_OK;
    }
    if (objc == 4 || objc == 5) {
	const char *op = Tcl_GetString(objv[2]), *sg = Tcl_GetString(objv[3]);
	int dis = (strcmp(op, "disable") == 0);
	Tcl_HashTable *t;
	Tcl_Interp *target = interp;
	int isNew;

	if (!dis && strcmp(op, "enable") != 0) {
	    goto usage;
	}
	m = MeaningFind(sg, (Tcl_Size) strlen(sg));
	if (m == NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "no meaning registered for {%s}", sg));
	    return TCL_ERROR;
	}
	if (Tcl_IsSafe(interp)) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    "a safe interpreter cannot change its meanings", -1));
	    return TCL_ERROR;
	}
	if (objc == 5) {
	    /* le maître règle un interpréteur enfant (sûr ou non) */
	    target = Tcl_GetChild(interp, Tcl_GetString(objv[4]));
	    if (target == NULL) {
		return TCL_ERROR;
	    }
	}
	t = MeaningsDisabled(target, 1);
	if (dis) {
	    Tcl_CreateHashEntry(t, m->sign, &isNew);
	} else {
	    Tcl_HashEntry *e = Tcl_FindHashEntry(t, m->sign);

	    if (e != NULL) {
		Tcl_DeleteHashEntry(e);
	    }
	}
	return TCL_OK;
    }
  usage:
    Tcl_WrongNumArgs(interp, 2, objv,
	    "?sign? | disable|enable sign ?childInterp?");
    return TCL_ERROR;
}

static int
AnnotMatchCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    int noCase = 0, match, i;
    Tcl_Obj *v, *h;
    const char *sign = "glob";
    Tcl_Size a = 2;

    if (objc == 5 && strcmp(Tcl_GetString(objv[2]), "-nocase") == 0) {
	noCase = 1;
	a = 3;
    } else if (objc != 4) {
	Tcl_WrongNumArgs(interp, 2, objv, "?-nocase? patternVar string");
	return TCL_ERROR;
    }
    v = Tcl_ObjGetVar2(interp, objv[a], NULL, TCL_LEAVE_ERR_MSG);
    if (v == NULL) {
	return TCL_ERROR;
    }
    h = TclGetLocalAnnotation(v);
    if (h == NULL) {
	h = ParamMarkFromFrame(interp, objv[a]);	/* 17 déc. */
    }
    if (h != NULL && !HeadCoreIs(h, "--")) {
	for (i = 0; TclPatternSigns[i] != NULL; i++) {
	    if (HeadCoreIs(h, TclPatternSigns[i])) {
		break;
	    }
	}
	if (TclPatternSigns[i] == NULL) {
	    Tcl_Obj *msg = Tcl_ObjPrintf("annotation \"%s\" on %s is not a "
		    "pattern meaning: must be ", Tcl_GetString(h),
		    Tcl_GetString(objv[a]));

	    AppendChoices(msg, TclPatternSigns, NULL);
	    Tcl_SetObjResult(interp, msg);
	    return TCL_ERROR;
	}
	sign = TclPatternSigns[i];
    }
    if (TclMeaningMatch(interp, sign, noCase, v, objv[a + 1], &match)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, Tcl_NewBooleanObj(match));
    return TCL_OK;
}

/* Le noyau de la tête d'une enveloppe de mot est-il core ? (tclProc.c) */
int
TclWordHeadIs(Tcl_Obj *w, const char *core)
{
    return TCL_WORD_P(w) && HeadCoreIs(TCL_WORD_HEAD(w), core);
}

/*
 * annot NOM		la préposition de l'actant rangé dans NOM (par le nom :
 *			$NOM est un pronom, il ne la porte pas)
 * annot NOM TABLE	la même, vérifiée contre TABLE (liste des prépositions
 *			admises pour cet argument ; vide : aucune) : erreur
 *			« unknown annotation "x" on NOM: must be … »
 * annot		l'adverbe de l'appel de la procédure courante
 * annot admit CMD PREPOSITIONS ?ADVERBES?
 *			la rection d'une commande ("*" : tout admis)
 */
static int
AnnotObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Obj *v, *h;

    (void) clientData;
    if (objc == 1) {
	CallFrame *f = ((Interp *) interp)->varFramePtr;

	while (f != NULL && !(f->isProcCallFrame & FRAME_IS_PROC)) {
	    f = f->callerVarPtr;
	}
	if (f == NULL || f->objc < 1) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "%s: not called from a procedure", Tcl_GetString(objv[0])));
	    return TCL_ERROR;
	}
	h = TclGetLocalAnnotation(f->objv[0]);
	Tcl_SetObjResult(interp, h ? h : Tcl_NewObj());
	return TCL_OK;
    }
    if (objc >= 2 && strcmp(Tcl_GetString(objv[1]), "meaning") == 0) {
	return AnnotMeaningCmd(interp, objc, objv);	/* 14 déc. */
    }
    if (objc >= 4 && strcmp(Tcl_GetString(objv[1]), "match") == 0) {
	return AnnotMatchCmd(interp, objc, objv);	/* 14 déc. */
    }
    if (objc == 3 && strcmp(Tcl_GetString(objv[2]), "-params") == 0) {
	/* annot NOM -params : les paramètres de sa tête qualifiée, un dict
	 * ({<<(enc=utf-8)}$t : enc utf-8 ; un drapeau nu vaut "") */
	Tcl_Obj *d;

	v = Tcl_ObjGetVar2(interp, objv[1], NULL, TCL_LEAVE_ERR_MSG);
	if (v == NULL || TclGetAnnotationParams(interp, v, &d) != TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_SetObjResult(interp, d);
	return TCL_OK;
    }
    if (objc == 2 || (objc == 3 && strcmp(Tcl_GetString(objv[1]), "admit"))) {
	v = Tcl_ObjGetVar2(interp, objv[1], NULL, TCL_LEAVE_ERR_MSG);
	if (v == NULL) {
	    return TCL_ERROR;
	}
	h = TclGetLocalAnnotation(v);
	if (h == NULL) {
	    h = ParamMarkFromFrame(interp, objv[1]);	/* 17 déc. */
	}
	if (h != NULL && HeadCoreIs(h, "--")) {
	    h = NULL;			/* {--} : « pas une option », rien à lire */
	}
	if (objc == 3 && h != NULL) {
	    h = WordHeadCoreObj(h);	/* TABLE : le noyau, vérifié et rendu */
	}
	if (objc == 3 && h != NULL) {
	    /* annot NOM TABLE : comme une option, la préposition de cet
	     * argument est vérifiée contre ce qu'il admet (la commande elle-même
	     * rapporte une annotation illégale ; la rection du verbe reste
	     * globale) */
	    Tcl_Size n, i;
	    Tcl_Obj **tv;

	    if (Tcl_ListObjGetElements(interp, objv[2], &n, &tv) != TCL_OK) {
		return TCL_ERROR;
	    }
	    for (i = 0; i < n; i++) {
		if (strcmp(Tcl_GetString(tv[i]), Tcl_GetString(h)) == 0) {
		    break;
		}
	    }
	    if (i == n) {
		Tcl_Obj *m = Tcl_ObjPrintf("unknown annotation \"%s\" on %s: ",
			Tcl_GetString(h), Tcl_GetString(objv[1]));

		if (n == 0) {
		    Tcl_AppendToObj(m, "it accepts none", -1);
		} else {
		    Tcl_AppendToObj(m, "must be ", -1);
		    AppendChoices(m, NULL, objv[2]);
		}
		Tcl_SetObjResult(interp, m);
		Tcl_SetErrorCode(interp, "TCL", "LOOKUP", "ANNOTATION",
			Tcl_GetString(h), (char *) NULL);
		return TCL_ERROR;
	    }
	}
	Tcl_SetObjResult(interp, h ? h : Tcl_NewObj());
	return TCL_OK;
    }
    if ((objc == 4 || objc == 5) && strcmp(Tcl_GetString(objv[1]), "admit") == 0) {
	Tcl_Command c = Tcl_GetCommandFromObj(interp, objv[2]);
	int any = 0;
	Tcl_Obj *p = objv[3], *a = (objc == 5) ? objv[4] : NULL;

	if (c == NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "unknown command \"%s\"", Tcl_GetString(objv[2])));
	    return TCL_ERROR;
	}
	if (strcmp(Tcl_GetString(p), "*") == 0) {
	    any = 1;
	    p = NULL;
	    a = NULL;
	}
	if (p != NULL) {
	    p = Tcl_DuplicateObj(p);
	    Tcl_IncrRefCount(p);
	}
	if (a != NULL) {
	    a = Tcl_DuplicateObj(a);
	    Tcl_IncrRefCount(a);
	}
	SetRection(interp, (Command *) c, p, a, any);
	return TCL_OK;
    }
    Tcl_WrongNumArgs(interp, 1, objv,
	    "?varName ?table?? | admit command prepositions ?adverbs?");
    return TCL_ERROR;
}

static void
AdmitByName(Tcl_Interp *interp, const char *name, const char *const *preps,
	const char *const *advs, int any)
{
    Tcl_Command c = Tcl_FindCommand(interp, name, NULL, TCL_GLOBAL_ONLY);

    if (c != NULL) {
	TclSetCommandAnnotations(interp, c, preps, advs, any);
    }
}

/*
 * 13 décembre : call VERBE ?ARG …? construit un appel, une valeur de type
 * command/l qui garde les têtes de ses mots (comme list, qui construit
 * aussi des données). Si le verbe existe déjà, sa rection est vérifiée
 * tout de suite : une tête qu'il ne régit pas est une erreur ici, et non
 * à l'évaluation. eval, uplevel, after… l'évaluent sans passer par sa
 * chaîne.
 */
static int
CallObjCmd(void *dummy, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Tcl_Obj *verb, *lst, *res = NULL;
    Tcl_Command cmd;
    TclType *tp = NULL;
    int rc;

    (void) dummy;
    if (objc < 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "command ?arg ...?");
	return TCL_ERROR;
    }
    verb = TCL_WORD_P(objv[1]) ? TCL_WORD_CONTENT(objv[1]) : objv[1];
    cmd = Tcl_GetCommandFromObj(interp, verb);
    if (cmd != NULL && TclWordLive != 0
	    && TclAnnotCheckRection(interp, cmd, objc - 1, objv + 1)
		    != TCL_OK) {
	return TCL_ERROR;		/* la rection, dès la construction */
    }
    {
	/* comme type cast command/l $lst */
	Tcl_Obj *tt = Tcl_NewStringObj("command/l", 9), *pushed;

	(void) tp;
	lst = Tcl_NewListObj(objc - 1, objv + 1);
	Tcl_IncrRefCount(tt);
	pushed = TclAnnotPush(lst, tt);
	Tcl_IncrRefCount(pushed);
	rc = TclAnnotSettle(interp, pushed, NULL, TCLA_SETTLE_CAST, &res);
	if (rc == TCL_OK) {
	    Tcl_SetObjResult(interp, res);
	}
	Tcl_DecrRefCount(pushed);
	Tcl_DecrRefCount(tt);
	return rc;
    }
}

/*
 * 13 décembre : la rection d'un appel construit (une valeur command/l : call,
 * puis linsert, lappend, lreplace, lset sur elle), si son verbe existe.
 */
int
TclAnnotCheckCallRection(Tcl_Interp *interp, Tcl_Obj *call)
{
    Tcl_Size n;
    Tcl_Obj **ev, *verb;
    Tcl_Command cmd;

    if (interp == NULL || TclWordLive == 0
	    || Tcl_ListObjGetElements(NULL, call, &n, &ev) != TCL_OK
	    || n == 0) {
	return TCL_OK;
    }
    verb = TCL_WORD_P(ev[0]) ? TCL_WORD_CONTENT(ev[0]) : ev[0];
    cmd = Tcl_FindCommand(interp, Tcl_GetString(verb), NULL, 0);
    if (cmd == NULL) {
	return TCL_OK;			/* vérifié à l'évaluation */
    }
    return TclAnnotCheckRection(interp, cmd, n, ev);
}

/*
 * 13 décembre : une tête de type sur l'argument liste d'une commande de
 * liste (linsert {command}$L …, lreplace, lappend {T}nom, lset {T}nom). La
 * valeur est lue dans ce type, et le résultat le garde. Une commande de
 * liste travaille sur la forme liste d'un appel : {command} sur une liste
 * ordinaire vaut command/l ; une valeur déjà typée command/X garde X si X
 * est en liste ; une variante qui n'est pas en liste (/s, /e) est refusée.
 */
static int
CastToText(Tcl_Interp *interp, Tcl_Obj *value, Tcl_Obj *tt, Tcl_Obj **resPtr)
{
    Tcl_Obj *pushed = TclAnnotPush(value, tt), *res = NULL;
    int rc;

    Tcl_IncrRefCount(pushed);
    rc = TclAnnotSettle(interp, pushed, NULL, TCLA_SETTLE_CAST, &res);
    Tcl_DecrRefCount(pushed);
    if (rc == TCL_OK) {
	Tcl_IncrRefCount(res);
	*resPtr = res;
    }
    return rc;
}

/* 13 décembre : un appel command/s converti en command/words (ses mots
 * source), compte 0 ; NULL si ce n'est pas un /s (ou s'il n'est pas une
 * commande seule : pas de message) */
Tcl_Obj *
TclCommandSToWords(Tcl_Interp *interp, Tcl_Obj *v)
{
    TclType *ct = NULL;
    const TclType *root;
    Tcl_Obj *c = NULL, *w;
    int cv = -1, wi;
    Tcl_Size len;
    const char *s;

    if (v == NULL || !TclTypedIsCommand(v)
	    || TclAnnotInfo(v, &c, &ct, &cv, NULL) != 1 || ct == NULL) {
	return NULL;
    }
    if (cv < 0 && ct->variantOf != NULL) {
	cv = (int) ct->variantIdx;
    }
    root = TclTypeSumRoot(ct);
    if (cv < 0 || cv >= root->nfields || root->fields[cv].name == NULL
	    || strcmp(Tcl_GetString(root->fields[cv].name), "s") != 0
	    || (wi = (int) TclTypeFieldIndex(root, "words")) < 0) {
	return NULL;
    }
    s = Tcl_GetStringFromObj(c, &len);
    w = TclWordsOfText(NULL, s, len);
    if (w == NULL) {
	return NULL;
    }
    (void) interp;
    {
	Tcl_Obj *r;

	Tcl_IncrRefCount(w);
	r = TclNewAnnotated(interp, (TclType *) root, wi, w);
	Tcl_DecrRefCount(w);
	return r;
    }
}

/* Un appel typé command/X : TCL_OK si X est en forme de liste, sinon
 * l'erreur (une commande de liste travaille sur la forme liste). Une valeur
 * qui n'est pas un appel : TCL_OK. */
int
TclCommandListForm(Tcl_Interp *interp, Tcl_Obj *v)
{
    TclType *ct = NULL;
    const TclType *root;
    int cv = -1;

    if (v == NULL || !TclTypedIsCommand(v)
	    || TclAnnotInfo(v, NULL, &ct, &cv, NULL) != 1 || ct == NULL) {
	return TCL_OK;
    }
    if (cv < 0 && ct->variantOf != NULL) {
	cv = (int) ct->variantIdx;
    }
    root = TclTypeSumRoot(ct);
    if (cv >= 0 && cv < root->nfields && root->fields[cv].type != NULL
	    && (root->fields[cv].type->kind == TCLT_LIST
	    || (root->fields[cv].name != NULL
	    && strcmp(Tcl_GetString(root->fields[cv].name), "s") == 0))) {
	/* /s : lu en mots (13 déc.), s'il est une commande seule */
	if (root->fields[cv].type->kind != TCLT_LIST) {
	    Tcl_Obj *c = NULL, *w;
	    Tcl_Size len;
	    const char *s;

	    (void) TclAnnotInfo(v, &c, NULL, NULL, NULL);
	    s = Tcl_GetStringFromObj(c, &len);
	    w = TclWordsOfText(interp, s, len);
	    if (w == NULL) {
		return TCL_ERROR;
	    }
	    TclDiscard(w);
	}
	return TCL_OK;
    }
    if (interp != NULL) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"a list command works on a command in list form, not on "
		"%s/%s", root->name, cv >= 0 && cv < root->nfields
		&& root->fields[cv].name ? Tcl_GetString(root->fields[cv].name)
		: "?"));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "LISTFORM", (char *) NULL);
    }
    return TCL_ERROR;
}

/* Le texte de type à appliquer (une référence), ou NULL (erreur posée). */
static Tcl_Obj *
ListFormType(Tcl_Interp *interp, Tcl_Obj *head, Tcl_Obj *content)
{
    Tcl_Size hl;
    const char *h = Tcl_GetStringFromObj(head, &hl);
    TclType *tp = TclTypeParse(interp, h, hl), *ct = NULL;
    const TclType *root;
    int v = -1;
    Tcl_Obj *tt;

    if (tp == NULL) {
	return NULL;			/* le message de TclTypeParse */
    }
    root = TclTypeSumRoot(tp);
    if (root == NULL || root->kind != TCLT_SUM || root->reserved != 1
	    || (strcmp(root->name, "command") != 0
		&& strcmp(root->name, "::command") != 0)) {
	tt = head;			/* un type de données */
	Tcl_IncrRefCount(tt);
	return tt;
    }
    if (tp->variantOf != NULL) {
	v = (int) tp->variantIdx;	/* {command/l} écrit */
	if (root->fields[v].name != NULL
		&& strcmp(Tcl_GetString(root->fields[v].name), "s") == 0) {
	    v = TclTypeFieldIndex(root, "words");	/* /s : ses mots */
	}
    } else if (TclTypedIsCommand(content)) {
	if (TclCommandListForm(interp, content) != TCL_OK) {
	    return NULL;
	}
	(void) TclAnnotInfo(content, NULL, &ct, &v, NULL);
	if (v < 0 && ct != NULL && ct->variantOf != NULL) {
	    v = (int) ct->variantIdx;
	}
	if (v >= 0 && v < root->nfields && root->fields[v].name != NULL
		&& strcmp(Tcl_GetString(root->fields[v].name), "s") == 0) {
	    /* un appel /s : ses mots (l'appelant l'a converti) */
	    v = TclTypeFieldIndex(root, "words");
	}
	if (v < 0 && ct != NULL && ct->variantOf != NULL) {
	    v = (int) ct->variantIdx;	/* la variante de la valeur */
	}
    } else {
	v = TclTypeFieldIndex(root, "l");	/* une liste ordinaire */
    }
    if (v < 0 || v >= root->nfields || root->fields[v].type == NULL
	    || root->fields[v].type->kind != TCLT_LIST) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"a list command works on a command in list form, not on "
		"%s/%s", root->name, v >= 0 && v < root->nfields
		&& root->fields[v].name ? Tcl_GetString(root->fields[v].name)
		: "?"));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "LISTFORM", (char *) NULL);
	return NULL;
    }
    tt = Tcl_ObjPrintf("%s/%s", root->name,
	    Tcl_GetString(root->fields[v].name));
    Tcl_IncrRefCount(tt);
    return tt;
}

/* L'argument liste : *valuePtr (une référence) dans le type de sa tête,
 * *typePtr ce type (une référence), ou NULL sans tête. */
int
TclListArgTyped(Tcl_Interp *interp, Tcl_Obj *word, Tcl_Obj **valuePtr,
	Tcl_Obj **typePtr)
{
    Tcl_Obj *content, *tt;
    int rc;

    *typePtr = NULL;
    if (!TCL_WORD_P(word)) {
	Tcl_IncrRefCount(word);
	*valuePtr = word;
	return TCL_OK;
    }
    content = TCL_WORD_CONTENT(word);
    tt = ListFormType(interp, TCL_WORD_HEAD(word), content);
    if (tt == NULL) {
	return TCL_ERROR;
    }
    {
	Tcl_Obj *wv = TclCommandSToWords(interp, content);

	if (wv == NULL && !TclIsAnnotated(content)
		&& strstr(Tcl_GetString(tt), "/words") != NULL) {
	    /* une liste de valeurs mise en mots : chacune un mot-valeur */
	    Tcl_Obj **ev, *wl;
	    Tcl_Size en, k;
	    TclType *ct = TclTypeParse(interp, "command", 7);

	    if (ct != NULL && Tcl_ListObjGetElements(interp, content, &en,
		    &ev) == TCL_OK) {
		wl = Tcl_NewListObj(0, NULL);
		for (k = 0; k < en; k++) {
		    Tcl_ListObjAppendElement(NULL, wl, TclWordsSourceOf(ev[k]));
		}
		Tcl_IncrRefCount(wl);
		wv = TclNewAnnotated(interp, ct,
			(int) TclTypeFieldIndex(ct, "words"), wl);
		Tcl_DecrRefCount(wl);
	    }
	}
	if (wv != NULL) {
	    *valuePtr = wv;		/* /s : ses mots, command/words */
	    Tcl_IncrRefCount(wv);
	    *typePtr = tt;
	    return TCL_OK;
	}
    }
    rc = CastToText(interp, content, tt, valuePtr);
    if (rc != TCL_OK) {
	Tcl_DecrRefCount(tt);
	return TCL_ERROR;
    }
    *typePtr = tt;
    return TCL_OK;
}

/* Le résultat d'une commande de liste dans le type de la tête (*resPtr,
 * une référence). */
int
TclListResultTyped(Tcl_Interp *interp, Tcl_Obj *tt, Tcl_Obj *result,
	Tcl_Obj **resPtr)
{
    if (tt == NULL) {
	Tcl_IncrRefCount(result);
	*resPtr = result;
	return TCL_OK;
    }
    return CastToText(interp, result, tt, resPtr);
}

/*
 * lappend {T}nom, lset {T}nom : la variable est de type T (un contrat, comme
 * set {T}nom). Sans contrat, sa valeur (ou la liste vide) est lue dans T et
 * le contrat posé ; avec le même contrat, rien ; un autre type : l'erreur de
 * set. *plainPtr : le nom sans tête (une référence).
 */
int
TclListVarTyped(Tcl_Interp *interp, Tcl_Obj *name, Tcl_Obj **plainPtr)
{
    Tcl_Obj *head = NULL, *plain, *cur, *tt, *val = NULL, *nv[3];
    int rc;

    if (!TCL_WORD_P(name)) {
	Tcl_IncrRefCount(name);
	*plainPtr = name;
	return TCL_OK;
    }
    head = TCL_WORD_HEAD(name);
    plain = TCL_WORD_CONTENT(name);
    Tcl_IncrRefCount(head);
    plain = Tcl_DuplicateObj(plain);
    Tcl_IncrRefCount(plain);
    cur = Tcl_ObjGetVar2(interp, plain, NULL, 0);
    if (cur == NULL) {
	cur = Tcl_NewObj();
    }
    Tcl_IncrRefCount(cur);
    tt = ListFormType(interp, head, cur);
    if (tt == NULL) {
	Tcl_DecrRefCount(head);
	Tcl_DecrRefCount(cur);
	Tcl_DecrRefCount(plain);
	return TCL_ERROR;
    }
    if (tt == head && TclAnnotInfo(cur, NULL, NULL, NULL, NULL) == 1) {
	/* une valeur déjà typée : set {T}nom dit l'erreur d'un autre type */
	val = cur;
	rc = TCL_OK;
    } else if ((val = TclCommandSToWords(interp, cur)) != NULL) {
	Tcl_IncrRefCount(val);		/* /s : ses mots, command/words */
	Tcl_DecrRefCount(cur);
	rc = TCL_OK;
    } else {
	/* une valeur ordinaire lue dans T ; pour command, la forme liste
	 * choisie (command/l, ou la variante de la valeur) */
	rc = CastToText(interp, cur, tt, &val);
	Tcl_DecrRefCount(cur);
    }
    if (rc == TCL_OK) {
	/* set {T}nom $val : pose ou vérifie le contrat */
	nv[0] = Tcl_NewStringObj("set", 3);
	nv[1] = TclAnnotPush(plain, head);
	nv[2] = val;
	Tcl_IncrRefCount(nv[0]);
	Tcl_IncrRefCount(nv[1]);
	rc = TclSetAnnotatedCmd(interp, 3, nv);
	Tcl_DecrRefCount(nv[0]);
	Tcl_DecrRefCount(nv[1]);
	Tcl_DecrRefCount(val);
    }
    Tcl_DecrRefCount(tt);
    Tcl_DecrRefCount(head);
    if (rc != TCL_OK) {
	Tcl_DecrRefCount(plain);
	return TCL_ERROR;
    }
    Tcl_ResetResult(interp);
    *plainPtr = plain;
    return TCL_OK;
}

/*
 * Le relais des commandes de liste : argument liste (linsert, lreplace) ou
 * nom de variable (lappend, lset) portant une tête de type. La commande
 * travaille sur le contenu ; le résultat est rendu dans le type de la tête
 * (variable : son contrat le retype au rangement).
 */
int
TclListCmdTyped(Tcl_Interp *interp, int objc, Tcl_Obj *const objv[],
	Tcl_ObjCmdProc *proc, int isVar)
{
    Tcl_Obj **nv, *val = NULL, *tt = NULL, *res;
    int i, rc;

    if (isVar) {
	rc = TclListVarTyped(interp, objv[1], &val);
    } else {
	rc = TclListArgTyped(interp, objv[1], &val, &tt);
    }
    if (rc != TCL_OK) {
	return TCL_ERROR;
    }
    nv = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * objc);
    for (i = 0; i < objc; i++) {
	nv[i] = (i == 1) ? val : objv[i];
    }
    rc = proc(NULL, interp, objc, nv);
    Tcl_Free(nv);
    Tcl_DecrRefCount(val);
    if (rc == TCL_OK && tt != NULL) {
	rc = TclListResultTyped(interp, tt, Tcl_GetObjResult(interp), &res);
	if (rc == TCL_OK) {
	    Tcl_SetObjResult(interp, res);
	    Tcl_DecrRefCount(res);
	}
    }
    if (tt != NULL) {
	Tcl_DecrRefCount(tt);
    }
    return rc;
}

/*
 * 17 décembre : mark, le nom des marques d'appel (TIP 1 : type, note,
 * mark). Une marque est jetée après l'appel : une substitution livre le
 * contenu, jamais la marque ; on la lit donc par le nom de la variable qui
 * a reçu le mot (un paramètre, un élément de args parcouru par foreach).
 *
 * mark			l'adverbe de l'appel de la procédure courante
 * mark get NOM ?TABLE?	la marque du mot rangé dans NOM, vérifiée contre TABLE
 * mark params NOM	les paramètres de sa marque qualifiée (un dict)
 * mark match ?-nocase? NOM CHAINE
 * mark meaning ?…?	le registre des significations
 * mark admit CMD PREPOSITIONS ?ADVERBES?
 *
 * annot reste un temps comme ancien nom (annot NOM, annot NOM -params…).
 */
static int
MarkObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    static const char *const subs[] = {
	"admit", "get", "match", "meaning", "params", NULL
    };
    enum { M_ADMIT, M_GET, M_MATCH, M_MEANING, M_PARAMS };
    Tcl_Obj *w[6];
    int idx;

    if (objc == 1) {
	return AnnotObjCmd(clientData, interp, objc, objv);
    }
    if (Tcl_GetIndexFromObj(interp, objv[1], subs, "subcommand", 0, &idx)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    switch (idx) {
    case M_GET:
	if (objc != 3 && objc != 4) {
	    Tcl_WrongNumArgs(interp, 2, objv, "varName ?marks?");
	    return TCL_ERROR;
	}
	w[0] = objv[0];
	w[1] = objv[2];
	if (objc == 4) {
	    w[2] = objv[3];
	}
	return AnnotObjCmd(clientData, interp, objc - 1, w);
    case M_PARAMS:
	if (objc != 3) {
	    Tcl_WrongNumArgs(interp, 2, objv, "varName");
	    return TCL_ERROR;
	}
	w[0] = objv[0];
	w[1] = objv[2];
	w[2] = Tcl_NewStringObj("-params", -1);
	{
	    int code;

	    Tcl_IncrRefCount(w[2]);
	    code = AnnotObjCmd(clientData, interp, 3, w);
	    Tcl_DecrRefCount(w[2]);
	    return code;
	}
    case M_MATCH:
	if (objc != 4 && objc != 5) {
	    Tcl_WrongNumArgs(interp, 2, objv, "?-nocase? varName string");
	    return TCL_ERROR;
	}
	return AnnotMatchCmd(interp, objc, objv);
    case M_MEANING:
	return AnnotMeaningCmd(interp, objc, objv);
    case M_ADMIT:
	if (objc != 4 && objc != 5) {
	    Tcl_WrongNumArgs(interp, 2, objv,
		    "command prepositions ?adverbs?");
	    return TCL_ERROR;
	}
	return AnnotObjCmd(clientData, interp, objc, objv);
    }
    return TCL_ERROR;
}

static void
AnnotWordInit(Tcl_Interp *interp)
{
    static const char *const lsearchPreps[] = {"~", "glob", "eq", "==", "%",
	    NULL};
    static const char *const uplevelPreps[] = {"^", NULL};	/* 14 déc. */
    static const char *const putsAdvs[] = {"-nonewline", NULL};
    static const char *const putsSources[] = {"<", "<@", "<<", ">", ">>",
	    ">@", NULL};
    static const char *const execAdvs[] = {"&", NULL};	/* {&}exec */
    static const char *const holders[] = {
	"set", "type",
	"call",
	"::tcl::verb::call",	/* 13 déc. : transparent, la cible régit */
	"annot", "mark", "annotate", "annotated", "note",
	/* les définisseurs lisent les types écrits sur les noms */
	"proc", "apply", "foreach", "lmap", "return", "::oo::define::method",
	"::oo::objdefine::method",
	"::oo::define::constructor", NULL
    };
    const char *const *n;

    Tcl_CreateObjCommand2(interp, "annot", AnnotObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "mark", MarkObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "call", CallObjCmd, NULL, NULL);
    for (n = holders; *n != NULL; n++) {
	AdmitByName(interp, *n, NULL, NULL, 1);
    }
    /* 17 déc. (étape 3) : les commandes de liste font des données */
    AdmitByName(interp, "list", NULL, NULL, 2);
    AdmitByName(interp, "linsert", NULL, NULL, 3);
    AdmitByName(interp, "lreplace", NULL, NULL, 3);
    AdmitByName(interp, "lappend", NULL, NULL, 4);
    AdmitByName(interp, "lset", NULL, NULL, 4);
    AdmitByName(interp, "lsearch", lsearchPreps, NULL, 0);
    AdmitByName(interp, "switch", TclPatternSigns, NULL, 0);	/* 14 déc. */
    AdmitByName(interp, "uplevel", uplevelPreps, NULL, 0);	/* 14 déc. */
    AdmitByName(interp, "puts", putsSources, putsAdvs, 0);
    AdmitByName(interp, "exec", TclPipeHeads, execAdvs, 0);	/* TIP 1 § 4 */
}

/*
 * 14 décembre : le préfixe du parseur {|<} (TIP 1) : lire la variable et lui
 * retirer sa référence d'un même geste. La variable reçoit la valeur vide
 * (elle existe toujours ; une trace d'écriture se déclenche comme pour
 * set x {}) ; la valeur rendue n'a plus que la référence de l'appelant :
 * la commande qui la reçoit peut la modifier sur place.
 * *valuePtr reçoit une référence (à rendre par l'appelant).
 */
int
TclMoveVar(
    Tcl_Interp *interp,
    Tcl_Obj *part1,
    Tcl_Obj *part2,		/* l'indice d'un élément de tableau, ou NULL */
    Tcl_Obj **valuePtr)
{
    Tcl_Obj *v = Tcl_ObjGetVar2(interp, part1, part2, TCL_LEAVE_ERR_MSG);
    Tcl_Obj *e;

    if (v == NULL) {
	return TCL_ERROR;
    }
    Tcl_IncrRefCount(v);
    TclNewObj(e);
    if (Tcl_ObjSetVar2(interp, part1, part2, e, TCL_LEAVE_ERR_MSG) == NULL) {
	Tcl_DecrRefCount(v);
	return TCL_ERROR;
    }
    *valuePtr = v;
    return TCL_OK;
}

/* ::tcl::move NOM ?INDICE? : la forme compilée de {|<}$nom, {|<}$nom(i) */
static int
MoveObjCmd(
    TCL_UNUSED(void *),
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const objv[])
{
    Tcl_Obj *v;

    if (objc != 2 && objc != 3) {
	Tcl_WrongNumArgs(interp, 1, objv, "varName ?index?");
	return TCL_ERROR;
    }
    if (TclMoveVar(interp, objv[1], objc == 3 ? objv[2] : NULL, &v)
	    != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, v);	/* la seule référence : le résultat */
    Tcl_DecrRefCount(v);
    return TCL_OK;
}

/* ::tcl::link MOT : la forme compilée de {&}MOT (TclLinkWord) */
static int
LinkObjCmd(
    TCL_UNUSED(void *),
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const objv[])
{
    Tcl_Obj *l;

    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "name");
	return TCL_ERROR;
    }
    if (TclLinkWord(interp, objv[1], &l) != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, l);
    return TCL_OK;
}

void
TclAnnotInit(Tcl_Interp *interp)
{
    Tcl_CreateObjCommand2(interp, "::tcl::move", MoveObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::link", LinkObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "note", TclNoteObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "annotate", TclAnnotatePublicObjCmd, NULL,
	    NULL);					/* v18h */
    Tcl_CreateObjCommand2(interp, "annotated", TclAnnotatedObjCmd, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::annotate", AnnotateObjCmd, NULL,
	    NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::annotraw", AnnotRawObjCmd, NULL,
	    NULL);
    Tcl_CreateObjCommand2(interp, "::tcl::annotlocal", AnnotLocalObjCmd, NULL,
	    NULL);
    AnnotWordInit(interp);
}

/* Le suffixe d'un mot annoté est-il littéral (que du texte) ? */
int
TclAnnotSuffixIsLiteral(Tcl_Token *tokenPtr, Tcl_Size count)
{
    Tcl_Size i;

    for (i = 0; i < count; i++) {
	if (tokenPtr[i].type != TCL_TOKEN_TEXT
		&& tokenPtr[i].type != TCL_TOKEN_BS) {
	    return 0;
	}
    }
    return 1;
}
