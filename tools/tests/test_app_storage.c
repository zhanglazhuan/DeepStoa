#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "app_storage.h"
#include "source_sync.h"
#include "index_store.h"

struct fdb_kvdb g_kvdb;
static bool mounted = true;
bool fs_control_is_mounted(void) { return mounted; }
fdb_blob_t fdb_blob_make(struct fdb_blob *b, const void *p, size_t n)
{ memset(b, 0, sizeof(*b)); b->buf = (void *)p; b->size = n; return b; }
size_t fdb_kv_get_blob(struct fdb_kvdb *db, const char *key, fdb_blob_t b)
{
    if (strcmp(key, "legacy")) { b->saved.len = 0; return 0; }
    const char value[] = "old-data";
    b->saved.len = sizeof(value);
    size_t n = b->buf ? (b->size < sizeof(value) ? b->size : sizeof(value)) : 0;
    if (n) memcpy((void *)b->buf, value, n);
    return n;
}
bool anki_storage_sync_decks(AnkiModel *m) { return true; }
bool anki_storage_sync_meta(AnkiModel *m) { return true; }
bool anki_model_add_deck(AnkiModel *m, const char *name, int parent)
{
    if (m->deck_count == ANKI_MAX_DECK_CAPACITY) return false;
    AnkiDeck *d = &m->decks[m->deck_count++];
    memset(d, 0, sizeof(*d)); d->deck_id = m->_id_generator++;
    d->parent_id = parent < 0 ? UINT32_MAX : m->decks[parent].deck_id;
    snprintf(d->name, sizeof(d->name), "%s", name); return true;
}
static void text_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb"); assert(f);
    assert(fwrite(text, 1, strlen(text), f) == strlen(text)); assert(!fclose(f));
}
static int deck(AnkiModel *m, const char *name)
{ for (unsigned i = 0; i < m->deck_count; ++i) if (!strcmp(m->decks[i].name, name)) return i; return -1; }
int main(void)
{
    mkdir("data", 0775);
    struct fdb_blob b;
    char out[32] = {0};
    assert(app_storage_get_blob("todolist", "legacy", fdb_blob_make(&b, out, sizeof(out))) == 9);
    assert(!strcmp(out, "old-data"));
    assert(app_storage_del("todolist", "legacy") == FDB_NO_ERR);
    assert(app_storage_get_blob("todolist", "legacy", fdb_blob_make(&b, out, sizeof(out))) == 0);
    assert(app_storage_set_blob("reader", "same", fdb_blob_make(&b, "reader", 7)) == FDB_NO_ERR);
    assert(app_storage_set_blob("chat", "same", fdb_blob_make(&b, "chat", 5)) == FDB_NO_ERR);
    assert(app_storage_set_blob("reader", "same", fdb_blob_make(&b, "new", 4)) == FDB_NO_ERR);
    assert(app_storage_get_blob("reader", "same", fdb_blob_make(&b, out, 2)) == 2 && b.saved.len == 4);
    assert(!memcmp(out, "ne", 2));
    assert(app_storage_set_blob("../escape", "key", &b) != FDB_NO_ERR);
    mounted = false;
    assert(app_storage_get_blob("reader", "same", fdb_blob_make(&b, out, sizeof(out))) == 0);
    assert(app_storage_set_blob("reader", "same", &b) != FDB_NO_ERR);
    mounted = true;

    assert(app_storage_ensure_dir("anki", "Language"));
    mkdir(ANKI_SOURCE_ROOT "/Language/English", 0775);
    mkdir(ANKI_SOURCE_ROOT "/Language/English/Level1", 0775);
    mkdir(ANKI_SOURCE_ROOT "/Language/English/Level1/Unit1", 0775);
    mkdir(ANKI_SOURCE_ROOT "/Other", 0775);
    mkdir(ANKI_SOURCE_ROOT "/Other/English", 0775);
    text_file(ANKI_SOURCE_ROOT "/Language/a.txt", "hello|world");
    text_file(ANKI_SOURCE_ROOT "/Language/b.txt", "\xef\xbb\xbf" "second|answer\n");
    text_file(ANKI_SOURCE_ROOT "/Language/English/Level1/Unit1/a.txt", "deep|nested\n");
    text_file(ANKI_SOURCE_ROOT "/Other/English/a.txt", "other|deck\n");
    text_file(ANKI_SOURCE_ROOT "/root.txt", "root|card\n");
    AnkiModel m = {0}; m.decks = calloc(ANKI_MAX_DECK_CAPACITY, sizeof(*m.decks));
    assert(m.decks); m._id_generator = m._cards_id_generator = 1;
    anki_source_sync_all(&m);
    assert(m.deck_count == 11);
    int language = deck(&m, "Language"), english = deck(&m, "English"), unit = deck(&m, "Unit1");
    assert(language >= 0 && english >= 0 && unit >= 0);
    assert(m.decks[english].parent_id == m.decks[language].deck_id);
    int real = -1, second = -1;
    for (int i = 0; i < m.deck_count; ++i) {
        if (m.decks[i].parent_id == m.decks[language].deck_id && !strcmp(m.decks[i].name, "a")) real = i;
        if (m.decks[i].parent_id == m.decks[language].deck_id && !strcmp(m.decks[i].name, "b")) second = i;
    }
    assert(real >= 0 && second >= 0 && deck(&m, "root") >= 0);
    assert(m.decks[deck(&m, "root")].parent_id == UINT32_MAX);
    CardIndex *cards = NULL; uint16_t count = 0;
    assert(anki_index_load_cards(m.decks[language].deck_id, &cards, &count) && count == 0);
    free(cards);
    assert(anki_index_load_cards(m.decks[second].deck_id, &cards, &count) && count == 1);
    CardPayload separate;
    assert(anki_source_load_payload(&m, &cards[0], &separate) && !strcmp(separate.front, "second"));
    free(cards);
    assert(anki_index_load_cards(m.decks[real].deck_id, &cards, &count) && count == 1);
    CardPayload payload;
    assert(anki_source_load_payload(&m, &cards[0], &payload));
    assert(!strcmp(payload.front, "hello"));
    uint32_t identity = cards[0].card_id;
    cards[0].due_timestamp = 123456;
    assert(anki_index_update_card(&cards[0])); free(cards);
    // Simulate an installed catalog using the old cache directory name.
    assert(!rename(ANKI_SOURCE_ROOT "/.cache", ANKI_SOURCE_ROOT "/.sources"));
    for (int i = 0; i < m.deck_count; ++i) {
        char legacy[sizeof(m.decks[i].sd_file_path)];
        const char *leaf = strrchr(m.decks[i].sd_file_path, '/') + 1;
        snprintf(legacy, sizeof(legacy), ANKI_SOURCE_ROOT "/.sources/%s", leaf);
        strcpy(m.decks[i].sd_file_path, legacy);
    }

    anki_source_sync_all(&m);
    assert(m.deck_count == 11);
    assert(anki_index_load_cards(m.decks[real].deck_id, &cards, &count) && count == 1);
    assert(cards[0].card_id == identity && cards[0].due_timestamp == 123456); free(cards);
    assert(strstr(m.decks[real].sd_file_path, "/.cache/"));
    assert(access(ANKI_SOURCE_ROOT "/.sources", 0) != 0);
    text_file(ANKI_SOURCE_ROOT "/Language/a.txt", "hello|updated\n");
    anki_source_sync_all(&m);
    assert(anki_index_load_cards(m.decks[real].deck_id, &cards, &count) && count == 1);
    assert(cards[0].card_id == identity && cards[0].due_timestamp == 123456);
    assert(anki_source_load_payload(&m, &cards[0], &payload) && !strcmp(payload.back, "updated"));
    free(cards);
    text_file(ANKI_SOURCE_ROOT "/Language/a.txt", "@id=same first|a\n@id=same second|b\n");
    anki_source_sync_all(&m);
    assert(anki_index_load_cards(m.decks[real].deck_id, &cards, &count) && count == 1);
    assert(anki_source_load_payload(&m, &cards[0], &payload) && !strcmp(payload.back, "updated"));
    free(cards);
    text_file(ANKI_SOURCE_ROOT "/Language/a.txt", "hello|updated\n");
    // Adding below an existing parent keeps stable parent IDs and card state.
    mkdir(ANKI_SOURCE_ROOT "/Language/NewChild", 0775);
    text_file(ANKI_SOURCE_ROOT "/Language/NewChild/cards.txt", "new|child\n");
    anki_source_sync_all(&m);
    assert(m.deck_count == 13);
    int child = deck(&m, "NewChild");
    assert(child >= 0 && m.decks[child].parent_id == m.decks[language].deck_id);
    unlink(ANKI_SOURCE_ROOT "/Language/NewChild/cards.txt");
    assert(!rmdir(ANKI_SOURCE_ROOT "/Language/NewChild"));
    anki_source_sync_all(&m);
    assert(m.deck_count == 11 && deck(&m, "NewChild") == -1);
    free(m.decks); anki_index_cache_clear();
    assert(app_storage_reset_state());
    assert(app_storage_get_blob("reader", "same", fdb_blob_make(&b, out, sizeof(out))) == 0);
    FILE *source = fopen(ANKI_SOURCE_ROOT "/Language/a.txt", "rb");
    assert(source); fclose(source);
    puts("PASS: SD blobs, legacy tombstones, app isolation, nested folder decks, UTF-8 BOM, stable review state");
}
