/*
 * =============================================================================
 * Cricbuzz HTML Scraping Client
 *
 * Description:
 * This program fetches live cricket scores by scraping HTML from Cricbuzz.
 * Uses HTML scraping with jansson for robust JSON parsing (improved version).
 * 
 * Improvements over test4.c:
 * - Uses jansson library for proper JSON parsing instead of fragile string matching
 * - More robust parsing of embedded JSON from HTML
 * - Better error handling
 *
 * Dependencies:
 * - libcurl (for fetching HTML)
 * - jansson (for parsing JSON embedded in HTML) - REQUIRED
 *
 * Compilation (macOS with Homebrew):
 * gcc test4_com.c -o test4_com -lcurl -ljansson
 * =============================================================================
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdbool.h>
#include <curl/curl.h>
#include <jansson.h>
#include <errno.h>
#include <unistd.h> // For sleep()
 
 // This struct will hold the data we get back from libcurl
 struct MemoryStruct {
   char *memory;
   size_t size;
 };
 
 /*
  * Data structure to hold the info for ONE match.
  */
 struct MatchInfo {
     long long id; // Match ID is now a number
     char *team1;
     char *team2;
     long long team1Id;        // Team 1 ID
     long long team2Id;        // Team 2 ID
     char *score1;
     char *score2;
     char *status;
     char *matchType;
     char *venue;
     char *series;             // Series name
     char *matchDesc;          // Match description (e.g., "3rd T20I", "Elite Group B")
     char *state;              // Match state (e.g., "In Progress", "Completed", "Innings Break")
     long long currBatTeamId;  // Currently batting team ID
     // --- Numeric tracking for preventing regression ---
     long long team1_runs;     // Team 1 total runs (highest from inngs1/inngs2)
     long long team1_wickets;  // Team 1 total wickets
     double team1_overs;       // Team 1 total overs
     long long team2_runs;     // Team 2 total runs (highest from inngs1/inngs2)
     long long team2_wickets;  // Team 2 total wickets
     double team2_overs;       // Team 2 total overs
     // --- DETAILS ---
     char *playerOfMatch;
     char *highestWicketTaker;
     char *highestRunScorer;
 };
 
 /*
  * Data structure to hold the list of all matches
  */
 struct MatchList {
     struct MatchInfo *matches; // A dynamic array of MatchInfo structs
     size_t count;              // How many matches are in the array
 };
 
 // This is the callback function that libcurl will call when it receives data
 static size_t
 WriteMemoryCallback(void *contents, size_t size, size_t nmemb, void *userp)
 {
   size_t realsize = size * nmemb;
   struct MemoryStruct *mem = (struct MemoryStruct *)userp;
 
   char *newptr = realloc(mem->memory, mem->size + realsize + 1);
   if(!newptr) {
     fprintf(stderr, "Out of memory (realloc returned NULL)\n");
     return 0;
   }
 
   mem->memory = newptr;
   memcpy(&(mem->memory[mem->size]), contents, realsize);
   mem->size += realsize;
   mem->memory[mem->size] = 0;
 
   return realsize;
 }
 
 /*
  * Helper function to extract text between HTML tags
  * Returns pointer to start of content, or NULL if not found
  * Caller should free the result
  */
 static char* extract_html_content(const char *html, const char *start_tag, const char *end_tag) {
     const char *start = strstr(html, start_tag);
     if (!start) return NULL;
     
     start += strlen(start_tag);
     const char *end = strstr(start, end_tag);
     if (!end) return NULL;
     
     size_t len = end - start;
     char *result = malloc(len + 1);
     if (!result) return NULL;
     
     strncpy(result, start, len);
     result[len] = '\0';
     
     // Trim whitespace - more efficient single-pass approach
     size_t trim_start = 0;
     size_t trim_end = len;
     
     // Find start of non-whitespace
     while (trim_start < trim_end && (result[trim_start] == ' ' || result[trim_start] == '\t' || 
                            result[trim_start] == '\n' || result[trim_start] == '\r')) {
         trim_start++;
     }
     
     // Find end of non-whitespace
     while (trim_end > trim_start && (result[trim_end - 1] == ' ' || result[trim_end - 1] == '\t' || 
                            result[trim_end - 1] == '\n' || result[trim_end - 1] == '\r')) {
         trim_end--;
     }
     
     // Move trimmed content to start
     if (trim_start > 0 || trim_end < len) {
         memmove(result, result + trim_start, trim_end - trim_start);
         result[trim_end - trim_start] = '\0';
     }
     
     return result;
 }
 
 /*
  * Helper function to extract attribute value from HTML
  */
 static char* extract_attr(const char *html, const char *attr_name) {
     char pattern[256];
     snprintf(pattern, sizeof(pattern), "%s=\"", attr_name);
     const char *start = strstr(html, pattern);
     if (!start) return NULL;
     
     start += strlen(pattern);
     const char *end = strchr(start, '"');
     if (!end) return NULL;
     
     size_t len = end - start;
     char *result = malloc(len + 1);
     if (!result) return NULL;
     
     strncpy(result, start, len);
     result[len] = '\0';
     return result;
 }
 
static int extract_year(const char *query) {
    for (int i = 0; query[i]; ++i) {
        if (isdigit((unsigned char)query[i]) &&
            isdigit((unsigned char)query[i + 1]) &&
            isdigit((unsigned char)query[i + 2]) &&
            isdigit((unsigned char)query[i + 3])) {
            char year_str[5];
            strncpy(year_str, &query[i], 4);
            year_str[4] = '\0';
            return atoi(year_str);
        }
    }
    return 0;
}

static void tolower_str(char *dst, const char *src, size_t maxlen) {
    size_t i;
    for (i = 0; src[i] && i < maxlen - 1; i++) {
        dst[i] = (char)tolower((unsigned char)src[i]);
    }
    dst[i] = '\0';
}

static void trim_whitespace(char *text) {
    if (!text) return;
    char *start = text;
    while (*start && isspace((unsigned char)*start)) start++;
    char *end = start + strlen(start);
    while (end > start && isspace((unsigned char)*(end - 1))) end--;
    size_t len = (size_t)(end - start);
    if (start != text) {
        memmove(text, start, len);
    }
    text[len] = '\0';
}

static void strip_html_tags(char *text) {
    if (!text) return;
    char *src = text;
    char *dst = text;
    int in_tag = 0;
    char last_written_char = '\0';

    while (*src) {
        if (*src == '<') {
            in_tag = 1;
            src++;
            continue;
        }
        if (*src == '>') {
            in_tag = 0;
            src++;
            if (dst > text && last_written_char != ' ' && last_written_char != '\0') {
                *dst++ = ' ';
                last_written_char = ' ';
            }
            continue;
        }
        if (in_tag) {
            src++;
            continue;
        }
        if (isspace((unsigned char)*src)) {
            if (dst > text && last_written_char != ' ' && last_written_char != '\0') {
                *dst++ = ' ';
                last_written_char = ' ';
            }
        } else {
            *dst++ = *src;
            last_written_char = *src;
        }
        src++;
    }
    *dst = '\0';
    trim_whitespace(text);
}

 // Forward declarations - Jansson-based parsing
 static const char* get_json_string(json_t *obj, const char *key);
 static long long get_json_integer(json_t *obj, const char *key);
 static double get_json_real(json_t *obj, const char *key);
 static char* unescape_json_string(const char *escaped);
 static int extract_and_parse_json_match(const char *html_pos, size_t html_len, struct MatchList *list, long long *match_id_counter);
 static void parse_match_score_from_jansson(json_t *match_obj, struct MatchInfo *match);
 static int parse_matchinfo_from_html(const char *html, struct MatchList *list);
 static const char* json_find_string_recursive(json_t *node, const char *target_key);
 static json_t* find_and_parse_embedded_json(const char *html, const char *key_to_find);
 static json_t* json_find_array_recursive(json_t *node, const char *target_key);
 static void json_scan_for_team_totals(json_t *node, long long team1Id, long long team2Id, struct MatchInfo *match);
 static void json_scan_totals_by_team_name(json_t *node, const char *team1, const char *team2, struct MatchInfo *match);
 static json_t* find_and_parse_first_script_json(const char *html);
 // NEW parser helpers
 static int parse_scorecard_from_json(const char *json_response, struct MatchInfo *match);
 static int parse_scorecard_from_html(const char *html, struct MatchInfo *match);
 
 /*
  * Helper function to extract number from string using strtoll (more robust)
  */
 static long long extract_number(const char *str) {
     if (!str) return 0;
     
     const char *num_start = str;
     // Find first digit
     while (*num_start && (*num_start < '0' || *num_start > '9')) num_start++;
     
     if (*num_start) {
         errno = 0; // Reset error number
         long long result = strtoll(num_start, NULL, 10);
         if (errno == ERANGE) {
             // Number was too big or too small
             return 0;
         }
         return result;
     }
     return 0;
 }
 
 /*
  * Jansson helper: Extract string from JSON object
  */
 static const char* get_json_string(json_t *obj, const char *key) {
     if (!json_is_object(obj)) return NULL;
     json_t *value = json_object_get(obj, key);
     if (json_is_string(value)) {
         return json_string_value(value);
     }
     return NULL;
 }
 
 /*
  * Jansson helper: Extract integer from JSON object
  */
 static long long get_json_integer(json_t *obj, const char *key) {
     if (!json_is_object(obj)) return 0;
     json_t *value = json_object_get(obj, key);
     if (json_is_integer(value)) {
         return json_integer_value(value);
     } else if (json_is_real(value)) {
         return (long long)json_real_value(value);
     }
     return 0;
 }
 
 /*
  * Jansson helper: Extract real (double) from JSON object
  */
 static double get_json_real(json_t *obj, const char *key) {
     if (!json_is_object(obj)) return 0.0;
     json_t *value = json_object_get(obj, key);
     if (json_is_real(value)) {
         return json_real_value(value);
     } else if (json_is_integer(value)) {
         return (double)json_integer_value(value);
     }
     return 0.0;
 }
 
 /*
  * Recursively search a JSON tree for a string value by key name.
  * Returns a borrowed pointer; caller should strdup if needed beyond node lifetime.
  */
 static const char* json_find_string_recursive(json_t *node, const char *target_key) {
     if (!node || !target_key) return NULL;
     if (json_is_object(node)) {
         const char *key;
         json_t *value;
         void *iter = json_object_iter(node);
         while (iter) {
             key = json_object_iter_key(iter);
             value = json_object_iter_value(iter);
             if (key && strcmp(key, target_key) == 0 && json_is_string(value)) {
                 return json_string_value(value);
             }
             const char *found = json_find_string_recursive(value, target_key);
             if (found) return found;
             iter = json_object_iter_next(node, iter);
         }
     } else if (json_is_array(node)) {
         size_t index;
         size_t size = json_array_size(node);
         for (index = 0; index < size; index++) {
             json_t *elem = json_array_get(node, index);
             const char *found = json_find_string_recursive(elem, target_key);
             if (found) return found;
         }
     }
     return NULL;
 }
 
 /* Recursively find the first array under the given key name */
 static json_t* json_find_array_recursive(json_t *node, const char *target_key) {
     if (!node || !target_key) return NULL;
     if (json_is_object(node)) {
         void *iter = json_object_iter(node);
         while (iter) {
             const char *key = json_object_iter_key(iter);
             json_t *value = json_object_iter_value(iter);
             if (key && strcmp(key, target_key) == 0 && json_is_array(value)) {
                 return value;
             }
             json_t *found = json_find_array_recursive(value, target_key);
             if (found) return found;
             iter = json_object_iter_next(node, iter);
         }
     } else if (json_is_array(node)) {
         size_t n = json_array_size(node);
         for (size_t i = 0; i < n; i++) {
             json_t *found = json_find_array_recursive(json_array_get(node, i), target_key);
             if (found) return found;
         }
     }
     return NULL;
 }
 
 /* Recursively scan for objects containing teamId and runs/wickets/overs and update totals */
 static void json_scan_for_team_totals(json_t *node, long long team1Id, long long team2Id, struct MatchInfo *match) {
     if (!node || !match) return;
     if (json_is_object(node)) {
         long long obj_team_id = get_json_integer(node, "teamId");
         if (obj_team_id == 0) obj_team_id = get_json_integer(node, "batTeamId");
         if (obj_team_id == 0) obj_team_id = get_json_integer(node, "battingTeamId");
         if (obj_team_id == 0) obj_team_id = get_json_integer(node, "bowlTeamId");
         if (obj_team_id == 0) obj_team_id = get_json_integer(node, "bowlingTeamId");

         if (obj_team_id == team1Id || obj_team_id == team2Id) {
             json_t *score_obj = json_object_get(node, "score");
             if (!json_is_object(score_obj)) score_obj = json_object_get(node, "inngs1");
             if (!json_is_object(score_obj)) score_obj = node;

             long long runs = get_json_integer(score_obj, "runs");
             long long wkts = get_json_integer(score_obj, "wickets");
             double overs = get_json_real(score_obj, "overs");

             json_t *inngs2_obj = json_object_get(node, "inngs2");
             if (json_is_object(inngs2_obj)) {
                 long long r2 = get_json_integer(inngs2_obj, "runs");
                 if (r2 > 0) {
                     runs += r2;
                     wkts += get_json_integer(inngs2_obj, "wickets");
                     overs += get_json_real(inngs2_obj, "overs");
                 }
             }

             if (obj_team_id == team1Id) {
                 match->team1_runs += runs;
                 match->team1_wickets += wkts;
                 match->team1_overs += overs;
             } else if (obj_team_id == team2Id) {
                 match->team2_runs += runs;
                 match->team2_wickets += wkts;
                 match->team2_overs += overs;
             }
         }
         void *iter = json_object_iter(node);
         while (iter) {
             json_scan_for_team_totals(json_object_iter_value(iter), team1Id, team2Id, match);
             iter = json_object_iter_next(node, iter);
         }
     } else if (json_is_array(node)) {
         size_t n = json_array_size(node);
         for (size_t i = 0; i < n; i++) {
             json_scan_for_team_totals(json_array_get(node, i), team1Id, team2Id, match);
         }
     }
 }
 
 /* Recursively scan using team names when teamId is missing */
 static void json_scan_totals_by_team_name(json_t *node, const char *team1, const char *team2, struct MatchInfo *match) {
     if (!node || !match) return;
     if (json_is_object(node)) {
         const char *obj_team_name = get_json_string(node, "teamName");
         if (!obj_team_name) obj_team_name = get_json_string(node, "name");
         if (obj_team_name && (team1 || team2)) {
             int is_t1 = (team1 && strcmp(obj_team_name, team1) == 0);
             int is_t2 = (!is_t1 && team2 && strcmp(obj_team_name, team2) == 0);
             if (is_t1 || is_t2) {
                 long long runs = get_json_integer(node, "runs");
                 long long wkts = get_json_integer(node, "wickets");
                 double overs = get_json_real(node, "overs");
                 if (is_t1) {
                     match->team1_runs += runs;
                     match->team1_wickets += wkts;
                     match->team1_overs += overs;
                 } else if (is_t2) {
                     match->team2_runs += runs;
                     match->team2_wickets += wkts;
                     match->team2_overs += overs;
                 }
             }
         }
         void *iter = json_object_iter(node);
         while (iter) {
             json_scan_totals_by_team_name(json_object_iter_value(iter), team1, team2, match);
             iter = json_object_iter_next(node, iter);
         }
     } else if (json_is_array(node)) {
         size_t n = json_array_size(node);
         for (size_t i = 0; i < n; i++) {
             json_scan_totals_by_team_name(json_array_get(node, i), team1, team2, match);
         }
     }
 }
 
 /*
  * Unescape JSON string (convert \" to " and \\ to \)
  */
 static char* unescape_json_string(const char *escaped) {
     if (!escaped) return NULL;
     size_t len = strlen(escaped);
     // Worst case output is <= input length (we reduce escapes); allocate len+1
     char *out = malloc(len + 1);
     if (!out) return NULL;
     size_t i = 0, j = 0;
     while (i < len) {
         if (escaped[i] == '\\' && i + 1 < len) {
             char c = escaped[i + 1];
             switch (c) {
                 case '"': out[j++] = '"'; i += 2; break;
                 case '\\': out[j++] = '\\'; i += 2; break;
                 case 'n': out[j++] = '\n'; i += 2; break;
                 case 'r': out[j++] = '\r'; i += 2; break;
                 case 't': out[j++] = '\t'; i += 2; break;
                 case 'b': out[j++] = '\b'; i += 2; break;
                 case 'f': out[j++] = '\f'; i += 2; break;
                 case 'u':
                     // Convert \\uXXXX -> \uXXXX so a subsequent JSON parse can decode unicode
                     out[j++] = '\\';
                     out[j++] = 'u';
                     i += 2;
                     // Copy up to 4 hex digits if present
                     for (int k = 0; k < 4 && i < len; k++, i++) {
                         out[j++] = escaped[i];
                     }
                     break;
                 default:
                     // Unknown escape, keep the char after backslash
                     out[j++] = c;
                     i += 2;
                     break;
             }
         } else {
             out[j++] = escaped[i++];
         }
     }
     out[j] = '\0';
     return out;
 }
 
 /*
  * Helper function to check if match is completed
  */
 static int is_match_completed(const char *status) {
     if (status) {
         if (strstr(status, "Result") != NULL ||
             strstr(status, "won") != NULL ||
             strstr(status, "drawn") != NULL ||
             strstr(status, "tied") != NULL ||
             strstr(status, "abandoned") != NULL ||
             strstr(status, "Match ended") != NULL ||
             strstr(status, "completed") != NULL) {
             return 1;
         }
     }
     return 0;
 }
 
 /*
  * Helper function to check if match is upcoming (not yet live)
  */
 static int is_match_upcoming(const char *status) {
     if (status) {
         if (strstr(status, "Upcoming") != NULL || 
             strstr(status, "Match starts") != NULL ||
             strstr(status, "starts at") != NULL) {
             return 1;
         }
     }
     return 0;
 }
 
 /*
  * Helper function to initialize a MatchInfo with default values
  */
 static void initMatchInfo(struct MatchInfo *match) {
     match->id = 0;
     match->team1 = strdup("");
     match->team2 = strdup("");
     match->team1Id = 0;
     match->team2Id = 0;
     match->score1 = strdup("");
     match->score2 = strdup("");
     match->status = strdup("");
     match->matchType = strdup("");
     match->venue = strdup("");
     match->series = strdup("");
     match->matchDesc = strdup("");
     match->state = strdup("");
     match->currBatTeamId = 0;
     match->team1_runs = 0;
     match->team1_wickets = 0;
     match->team1_overs = 0.0;
     match->team2_runs = 0;
     match->team2_wickets = 0;
     match->team2_overs = 0.0;
     match->playerOfMatch = strdup("");
     match->highestWicketTaker = strdup("");
     match->highestRunScorer = strdup("");
 }
 
 /*
  * Helper function to free all memory inside a MatchInfo struct
  */
 static void freeMatchInfo(struct MatchInfo *match) {
     if (match->team1) free(match->team1);
     if (match->team2) free(match->team2);
     if (match->score1) free(match->score1);
     if (match->score2) free(match->score2);
     if (match->status) free(match->status);
     if (match->matchType) free(match->matchType);
     if (match->venue) free(match->venue);
     if (match->series) free(match->series);
     if (match->matchDesc) free(match->matchDesc);
     if (match->state) free(match->state);
     if (match->playerOfMatch) free(match->playerOfMatch);
     if (match->highestWicketTaker) free(match->highestWicketTaker);
     if (match->highestRunScorer) free(match->highestRunScorer);
 }
 
 /*
  * Helper function to free the entire match list
  */
 static void freeMatchList(struct MatchList *list) {
     if (list->matches) {
         for (size_t i = 0; i < list->count; i++) {
             freeMatchInfo(&list->matches[i]);
         }
         free(list->matches);
         list->matches = NULL;
         list->count = 0;
     }
 }
 
 /*
  * Helper function to add a match to the list
  * Returns 1 on success, 0 on failure
  */
 static int addMatch(struct MatchList *list, struct MatchInfo match) {
     struct MatchInfo *new_matches = realloc(list->matches, (list->count + 1) * sizeof(struct MatchInfo));
     if (new_matches) {
         list->matches = new_matches;
         list->matches[list->count] = match;
         list->count++;
         return 1;
     } else {
         fprintf(stderr, "Failed to allocate memory for match list\n");
         return 0;
     }
 }
 
 /*
  * Prints the details for a single match.
  */
 static void printMatchDetails(const struct MatchInfo *selected) {
     printf("\n==================================================\n");
     printf("                 MATCH DETAILS\n");
     printf("==================================================\n");

     printf("\n--- Match Information ---\n");
     printf("Match ID:    %lld\n", selected->id);
     printf("Teams:       %s vs %s\n",
            selected->team1 && strlen(selected->team1) > 0 ? selected->team1 : "N/A",
            selected->team2 && strlen(selected->team2) > 0 ? selected->team2 : "N/A");

    if (selected->team1Id > 0) {
        printf("Team 1 ID:   %lld\n", selected->team1Id);
    }
    if (selected->team2Id > 0) {
        printf("Team 2 ID:   %lld\n", selected->team2Id);
    }

    if (selected->series && strlen(selected->series) > 0) {
        printf("Series:      %s\n", selected->series);
    }

    if (selected->matchDesc && strlen(selected->matchDesc) > 0) {
        printf("Match:       %s\n", selected->matchDesc);
    }

    if (selected->matchType && strlen(selected->matchType) > 0) {
        printf("Format:      %s\n", selected->matchType);
    }

    if (selected->venue && strlen(selected->venue) > 0) {
        printf("Venue:       %s\n", selected->venue);
    }

    printf("\n--- Match Status ---\n");
    if (selected->status && strlen(selected->status) > 0) {
        printf("Status:      %s\n", selected->status);
    } else {
        printf("Status:      N/A\n");
    }
    if (selected->state && strlen(selected->state) > 0) {
        printf("State:       %s\n", selected->state);
    }

    if (selected->currBatTeamId > 0) {
        const char *batting_team = NULL;
        if (selected->currBatTeamId == selected->team1Id) {
            batting_team = selected->team1;
        } else if (selected->currBatTeamId == selected->team2Id) {
            batting_team = selected->team2;
        }
        if (batting_team && strlen(batting_team) > 0) {
            printf("Batting:     %s (ID: %lld)\n", batting_team, selected->currBatTeamId);
        } else {
            printf("Batting:     Team ID %lld (currently batting)\n", selected->currBatTeamId);
        }
    }

    int has_score1 = (selected->score1 && strlen(selected->score1) > 0);
    int has_score2 = (selected->score2 && strlen(selected->score2) > 0);
    int has_numeric_data = (selected->team1_runs > 0 || selected->team1_overs > 0.0 || selected->team1_wickets > 0 ||
                            selected->team2_runs > 0 || selected->team2_overs > 0.0 || selected->team2_wickets > 0);

    if (has_score1 || has_score2 || has_numeric_data) {
        printf("\n--- Score Details ---\n");

        if (selected->team1 && strlen(selected->team1) > 0) {
            printf("\n%s:\n", selected->team1);
        } else {
            printf("\nTeam 1:\n");
        }

        if (has_score1) {
            printf("  Score:     %s\n", selected->score1);
        }

        if (selected->team1_runs > 0 || selected->team1_overs > 0.0 || selected->team1_wickets > 0) {
            printf("  Runs:      %lld\n", selected->team1_runs);
            printf("  Wickets:   %lld\n", selected->team1_wickets);
            printf("  Overs:     %.1f\n", selected->team1_overs);
        } else if (!has_score1) {
            printf("  Score:     Not yet available\n");
        }

        if (selected->team2 && strlen(selected->team2) > 0) {
            printf("\n%s:\n", selected->team2);
        } else {
            printf("\nTeam 2:\n");
        }

        if (has_score2) {
            printf("  Score:     %s\n", selected->score2);
        }

        if (selected->team2_runs > 0 || selected->team2_overs > 0.0 || selected->team2_wickets > 0) {
            printf("  Runs:      %lld\n", selected->team2_runs);
            printf("  Wickets:   %lld\n", selected->team2_wickets);
            printf("  Overs:     %.1f\n", selected->team2_overs);
        } else if (!has_score2) {
            printf("  Score:     Not yet available\n");
        }
    } else {
        printf("\n--- Score Details ---\n");
        printf("No score data available yet.\n");
    }

    int match_completed = is_match_completed(selected->status) ||
                          (selected->state && (strcmp(selected->state, "Completed") == 0 ||
                                               strcmp(selected->state, "Result") == 0));
    int has_pom = (match_completed && selected->playerOfMatch && strlen(selected->playerOfMatch) > 0);
    int has_hrs = (selected->highestRunScorer && strlen(selected->highestRunScorer) > 0);
    int has_hwt = (selected->highestWicketTaker && strlen(selected->highestWicketTaker) > 0);

    if (has_pom || has_hrs || has_hwt) {
        printf("\n--- Match Overview ---\n");
        if (has_pom) {
            printf("Player of the Match:  %s\n", selected->playerOfMatch);
        }
        if (has_hrs) {
            printf("Highest Run Scorer:   %s\n", selected->highestRunScorer);
        }
        if (has_hwt) {
            printf("Highest Wicket Taker: %s\n", selected->highestWicketTaker);
        }
    }

    printf("\n--- Data Summary ---\n");
    printf("Extracted Fields: Match ID, Teams (names + IDs), Series, Match Description,\n");
    printf("                 Format, Venue, Status, State, Current Batting Team,\n");
    printf("                 Scores (formatted + numeric: runs/wickets/overs for both teams),\n");
    printf("                 Player of Match\n");

    printf("\n==================================================\n");
}
 
 /*
  * Extract JSON data from HTML (Cricbuzz embeds JSON in script tags)
  */
 static char* extract_json_from_html(const char *html) {
     if (!html) return NULL;
     
     // Look for JSON data embedded in the HTML
     // Cricbuzz embeds data in patterns like: "typeMatches":[{...}]
     const char *json_start = strstr(html, "\"typeMatches\"");
     if (!json_start) {
         // Try alternative pattern
         json_start = strstr(html, "{\"matchType\"");
         if (!json_start) {
             json_start = strstr(html, "\"matchInfo\"");
         }
     }
     
     if (!json_start) return NULL;
     
     // Find the start of the JSON object (go back to find opening brace)
     const char *obj_start = json_start;
     while (obj_start > html && *obj_start != '{') {
         obj_start--;
     }
     if (*obj_start != '{') return NULL;
     
     // Find the matching closing brace
     int brace_count = 0;
     const char *pos = obj_start;
     while (*pos) {
         if (*pos == '{') brace_count++;
         else if (*pos == '}') {
             brace_count--;
             if (brace_count == 0) {
                 // Found the closing brace
                 size_t len = pos - obj_start + 1;
                 char *json = malloc(len + 1);
                 if (!json) return NULL;
                 strncpy(json, obj_start, len);
                 json[len] = '\0';
                 return json;
             }
         }
         pos++;
     }
     
     return NULL;
 }
 
 /*
  * Generic helper to find a JSON blob in HTML, unescape it if needed, and parse with jansson.
  * key_to_find: JSON key to search as an anchor (tries escaped and unescaped forms).
  * Returns: json_t* root object on success (caller must json_decref), or NULL.
  */
 static json_t* find_and_parse_embedded_json(const char *html, const char *key_to_find) {
     if (!html || !key_to_find) return NULL;
     size_t html_len = strlen(html);
 
     char escaped_key[256];
     char unescaped_key[256];
     snprintf(escaped_key, sizeof(escaped_key), "\\\"%s\\\"", key_to_find);
     snprintf(unescaped_key, sizeof(unescaped_key), "\"%s\"", key_to_find);
 
     const char *pos = strstr(html, escaped_key);
     if (!pos) pos = strstr(html, unescaped_key);
     if (!pos) {
         #ifdef DEBUG_JSON_DUMP
         fprintf(stderr, "[DEBUG] Anchor key not found: %s\n", key_to_find);
         #endif
         return NULL;
     }
 
     // Walk back to opening brace
     const char *obj_start = pos;
     const char *html_start = html;
     while (obj_start > html_start && *obj_start != '{') obj_start--;
     if (*obj_start != '{') return NULL;
 
     // Walk forward to matching closing brace with bounds check
     int brace_count = 0;
     const char *obj_end = obj_start;
     while (obj_end < html + html_len && *obj_end) {
         if (*obj_end == '{') brace_count++;
         else if (*obj_end == '}') {
             brace_count--;
             if (brace_count == 0) {
                 size_t json_len = (size_t)(obj_end - obj_start + 1);
                 char *json_str = malloc(json_len + 1);
                 if (!json_str) return NULL;
                 strncpy(json_str, obj_start, json_len);
                 json_str[json_len] = '\0';
 
                 // Unescape if it looks escaped
                 char *prepared = json_str;
                 if (strstr(json_str, "\\\"")) {
                     char *unescaped = unescape_json_string(json_str);
                     if (unescaped) {
                         free(json_str);
                         prepared = unescaped;
                     }
                 }
 
                 json_error_t error;
                 json_t *root = json_loads(prepared, 0, &error);
                 free(prepared);
                 if (!root) {
                     fprintf(stderr, "Failed to parse embedded JSON (%s): %s\n", key_to_find, error.text);
                 }
                 return root;
             }
         }
         obj_end++;
     }
     return NULL;
 }
 
 /* Fallback: iterate <script> tags, try to parse the first JSON-looking block inside */
 static json_t* find_and_parse_first_script_json(const char *html) {
     if (!html) return NULL;
     const char *p = html;
     size_t html_len = strlen(html);
     while ((p = strstr(p, "<script")) != NULL) {
         const char *gt = strchr(p, '>');
         if (!gt) break;
         const char *script_start = gt + 1;
         const char *script_end = strstr(script_start, "</script>");
         if (!script_end) break;
         // Find first '{' in this script
         const char *obj_start = strchr(script_start, '{');
         if (obj_start && obj_start < script_end) {
             int brace = 0;
             const char *pos = obj_start;
             while (pos < script_end && pos < html + html_len && *pos) {
                 if (*pos == '{') brace++;
                 else if (*pos == '}') {
                     brace--;
                     if (brace == 0) {
                         size_t json_len = (size_t)(pos - obj_start + 1);
                         char *json_str = malloc(json_len + 1);
                         if (!json_str) return NULL;
                         strncpy(json_str, obj_start, json_len);
                         json_str[json_len] = '\0';
                         char *prepared = json_str;
                         if (strstr(json_str, "\\\"")) {
                             char *unescaped = unescape_json_string(json_str);
                             if (unescaped) { free(json_str); prepared = unescaped; }
                         }
                         json_error_t err;
                         json_t *root = json_loads(prepared, 0, &err);
                         free(prepared);
                         if (root) return root;
                         break;
                     }
                 }
                 pos++;
             }
         }
         p = script_end + 9; // strlen("</script>")
     }
     return NULL;
 }
 
 /*
  * Parse JSON-like string to extract match information
  * Cricbuzz embeds JSON in HTML, so we extract it and parse it
  */
 static int parse_json_matches_from_html(const char *html, struct MatchList *list) {
     if (!html) return 0;
     
     // Parse matchInfo directly from HTML (Cricbuzz embeds JSON strings in HTML)
     // This is simpler than trying to extract complete JSON objects
     return parse_matchinfo_from_html(html, list);
 }
 
 
 /*
  * Helper to extract team info from JSON string
  */
 static void extract_team_from_json(const char *json, const char *team_key, char **team_name, long long *team_id) {
     char pattern[64];
     snprintf(pattern, sizeof(pattern), "\"%s\"", team_key);
     const char *team_pos = strstr(json, pattern);
     if (!team_pos) return;
     
     // Find teamName
     const char *name_pos = strstr(team_pos, "\"teamName\"");
     if (name_pos) {
         const char *quote1 = strchr(name_pos, '"');
         if (quote1) {
             const char *quote2 = strchr(quote1 + 1, '"');
             if (quote2) {
                 quote1 = strchr(quote2 + 1, '"');
                 if (quote1) {
                     quote2 = strchr(quote1 + 1, '"');
                     if (quote2) {
                         size_t len = quote2 - quote1 - 1;
                         free(*team_name);
                         *team_name = malloc(len + 1);
                         if (*team_name) {
                             strncpy(*team_name, quote1 + 1, len);
                             (*team_name)[len] = '\0';
                         }
                     }
                 }
             }
         }
     }
     
     // Find teamId
     const char *id_pos = strstr(team_pos, "\"teamId\"");
     if (id_pos && team_id) {
         *team_id = extract_number(id_pos);
     }
 }
 
 /*
  * Helper to extract string value from JSON with escape handling
  * Handles both \"key\" and "key" patterns
  */
 static void extract_string_from_json_with_escape(const char *json, size_t max_len, const char *key, char **result) {
     if (!json || !key || max_len == 0) return;
     
     // Try escaped pattern first: \"key\"
     char escaped_key[128];
     snprintf(escaped_key, sizeof(escaped_key), "\\\"%s\\\"", key);
     const char *key_pos = strstr(json, escaped_key);
     
     // Try unescaped pattern: "key"
     if (!key_pos) {
         char unescaped_key[128];
         snprintf(unescaped_key, sizeof(unescaped_key), "\"%s\"", key);
         key_pos = strstr(json, unescaped_key);
     }
     
     if (!key_pos || (size_t)(key_pos - json) >= max_len) return;
     
     // Skip past the key and find the colon
     const char *colon = strchr(key_pos, ':');
     if (!colon || (size_t)(colon - json) >= max_len) return;
     
     // Skip whitespace after colon
     const char *value_start = colon + 1;
     while (value_start < json + max_len && (*value_start == ' ' || *value_start == '\t')) value_start++;
     
     // If it's a string value (starts with quote or escaped quote)
     int is_escaped = (value_start + 1 < json + max_len && value_start[0] == '\\' && value_start[1] == '"');
     
     if (value_start < json + max_len && (*value_start == '"' || is_escaped)) {
         if (is_escaped) {
             value_start += 2; // Skip \"
             // Now find the closing \" (not just ")
             const char *value_end = value_start;
             while (value_end + 1 < json + max_len) {
                 if (value_end[0] == '\\' && value_end[1] == '"') {
                     // Found closing \"
                     break;
                 }
                 // Handle escaped backslashes
                 if (value_end[0] == '\\' && value_end + 1 < json + max_len && value_end[1] == '\\') {
                     value_end += 2;
                 } else {
                     value_end++;
                 }
             }
             if (value_end + 1 < json + max_len && value_end[0] == '\\' && value_end[1] == '"') {
                 size_t len = value_end - value_start;
                 free(*result);
                 *result = malloc(len + 1);
                 if (*result) {
                     strncpy(*result, value_start, len);
                     (*result)[len] = '\0';
                 }
             }
         } else {
             // Unescaped JSON
             value_start++; // Skip "
             const char *value_end = value_start;
             while (value_end < json + max_len && *value_end != '"') {
                 if (*value_end == '\\' && value_end + 1 < json + max_len && *(value_end + 1)) {
                     value_end += 2; // Skip escaped characters
                 } else {
                     value_end++;
                 }
             }
             if (value_end < json + max_len && *value_end == '"') {
                 size_t len = value_end - value_start;
                 free(*result);
                 *result = malloc(len + 1);
                 if (*result) {
                     strncpy(*result, value_start, len);
                     (*result)[len] = '\0';
                 }
             }
         }
     }
 }
 
 /*
  * Helper to extract team info from JSON with escape handling
  */
 static void extract_team_from_json_with_escape(const char *json, size_t max_len, const char *team_key, 
                                                 char **team_name, long long *team_id) {
     if (!json || !team_key || max_len == 0) return;
     
     // Find the team object (try escaped and unescaped)
     char escaped_pattern[128];
     snprintf(escaped_pattern, sizeof(escaped_pattern), "\\\"%s\\\"", team_key);
     const char *team_pos = strstr(json, escaped_pattern);
     
     if (!team_pos) {
         char unescaped_pattern[128];
         snprintf(unescaped_pattern, sizeof(unescaped_pattern), "\"%s\"", team_key);
         team_pos = strstr(json, unescaped_pattern);
     }
     
     if (!team_pos || (size_t)(team_pos - json) >= max_len) return;
     
     const char *search_end = json + max_len;
     const char *search_start = team_pos;
     if (search_start + 500 > search_end) {
         search_end = search_start + 500; // Limit search to 500 chars from team_pos
     }
     
     // Find teamName (try escaped and unescaped)
     const char *name_pos = strstr(search_start, "\\\"teamName\\\"");
     if (!name_pos || name_pos >= search_end) {
         name_pos = strstr(search_start, "\"teamName\"");
     }
     
     if (name_pos && name_pos < search_end) {
         // Extract the value
         const char *colon = strchr(name_pos, ':');
         if (colon && colon < search_end) {
             const char *value_start = colon + 1;
             while (value_start < search_end && (*value_start == ' ' || *value_start == '\t')) value_start++;
             
             // Check if we're in escaped JSON mode (look for \")
             int is_escaped = (value_start + 1 < search_end && value_start[0] == '\\' && value_start[1] == '"');
             
             if (value_start < search_end && (*value_start == '"' || is_escaped)) {
                 if (is_escaped) {
                     value_start += 2; // Skip \"
                     // Now find the closing \"
                     const char *value_end = value_start;
                     while (value_end + 1 < search_end) {
                         if (value_end[0] == '\\' && value_end[1] == '"') {
                             // Found closing \"
                             break;
                         }
                         // Handle escaped backslashes
                         if (value_end[0] == '\\' && value_end + 1 < search_end && value_end[1] == '\\') {
                             value_end += 2;
                         } else {
                             value_end++;
                         }
                     }
                     if (value_end + 1 < search_end && value_end[0] == '\\' && value_end[1] == '"') {
                         size_t len = value_end - value_start;
                         free(*team_name);
                         *team_name = malloc(len + 1);
                         if (*team_name) {
                             strncpy(*team_name, value_start, len);
                             (*team_name)[len] = '\0';
                         }
                     }
                 } else {
                     // Unescaped JSON
                     value_start++; // Skip "
                     const char *value_end = value_start;
                     while (value_end < search_end && *value_end != '"') {
                         if (*value_end == '\\' && value_end + 1 < search_end) value_end += 2;
                         else value_end++;
                     }
                     if (value_end < search_end && *value_end == '"') {
                         size_t len = value_end - value_start;
                         free(*team_name);
                         *team_name = malloc(len + 1);
                         if (*team_name) {
                             strncpy(*team_name, value_start, len);
                             (*team_name)[len] = '\0';
                         }
                     }
                 }
             }
         }
     }
     
     // Find teamId
     const char *id_pos = strstr(search_start, "\\\"teamId\\\"");
     if (!id_pos || id_pos >= search_end) {
         id_pos = strstr(search_start, "\"teamId\"");
     }
     if (id_pos && id_pos < search_end && team_id) {
         *team_id = extract_number(id_pos);
     }
 }
 
 /*
  * Helper to extract string value from JSON
  */
 static void extract_string_from_json(const char *json, const char *key, char **result) {
     const char *key_pos = strstr(json, key);
     if (!key_pos) return;
     
     // Skip past the key and find the colon
     const char *colon = strchr(key_pos, ':');
     if (!colon) return;
     
     // Skip whitespace after colon
     const char *value_start = colon + 1;
     while (*value_start && (*value_start == ' ' || *value_start == '\t')) value_start++;
     
     // If it's a string value (starts with quote)
     if (*value_start == '"') {
         value_start++; // Skip opening quote
         const char *value_end = value_start;
         while (*value_end && *value_end != '"') {
             if (*value_end == '\\' && *(value_end + 1)) {
                 value_end += 2; // Skip escaped characters
             } else {
                 value_end++;
             }
         }
         if (*value_end == '"') {
             size_t len = value_end - value_start;
             free(*result);
             *result = malloc(len + 1);
             if (*result) {
                 strncpy(*result, value_start, len);
                 (*result)[len] = '\0';
             }
         }
     }
 }
 
 // Old string-based parsing functions removed - now using jansson-based parsing
 
 /*
  * Parse matchInfo directly from HTML - Cricbuzz embeds JSON data in HTML
  * Uses jansson for robust JSON parsing instead of fragile string matching
  */
 static int parse_matchinfo_from_html(const char *html, struct MatchList *list) {
     if (!html) return 0;
     
     const char *pos = html;
     long long match_id_counter = 1;
     size_t html_len = strlen(html);
     
     // Find all "matchInfo" occurrences in the HTML
     // Try escaped first: \"matchInfo\" (more common in Cricbuzz HTML)
     pos = html;
     while ((pos = strstr(pos, "\\\"matchInfo\\\"")) != NULL && pos < html + html_len) {
         // Extract and parse match using jansson
         if (!extract_and_parse_json_match(pos, html_len - (pos - html), list, &match_id_counter)) {
             break;
         }
         if (match_id_counter > 200) break; // Safety limit
         pos++;
     }
     
     // Also try unescaped: "matchInfo"
     pos = html;
     while ((pos = strstr(pos, "\"matchInfo\"")) != NULL && pos < html + html_len) {
         // Extract and parse match using jansson
         if (!extract_and_parse_json_match(pos, html_len - (pos - html), list, &match_id_counter)) {
             break;
         }
         if (match_id_counter > 200) break; // Safety limit
         pos++;
     }
     
     return list->count > 0;
 }
 
 /*
  * Extract a JSON object string and parse it with jansson
  * This replaces the fragile string-based parsing with robust jansson parsing
  */
 static int extract_and_parse_json_match(const char *html_pos, size_t html_len, 
                                                    struct MatchList *list, long long *match_id_counter) {
     if (!html_pos || html_len == 0) return 0;
     
     // Find the start of the matchInfo object (go back to find opening brace)
     const char *obj_start = html_pos;
     size_t max_search = (html_len > 2000) ? 2000 : html_len;
     
     // Go back to find opening brace
     const char *search_start = (html_pos - 500 > html_pos - html_len) ? html_pos - html_len : html_pos - 500;
     if (search_start < html_pos) {
         while (obj_start > search_start && *obj_start != '{') obj_start--;
     }
     if (*obj_start != '{') return 0;
     
     // Find the matching closing brace
     int brace_count = 0;
     const char *pos = obj_start;
     const char *search_end = html_pos + max_search;
     const char *html_end = html_pos + html_len;
     while (pos < search_end && pos < html_end && *pos) {
         if (*pos == '{') brace_count++;
         else if (*pos == '}') {
             brace_count--;
             if (brace_count == 0) {
                 // Found complete JSON object
                 size_t json_len = pos - obj_start + 1;
                 char *json_str = malloc(json_len + 1);
                 if (!json_str) return 0;
                 
                 strncpy(json_str, obj_start, json_len);
                 json_str[json_len] = '\0';
                 
                 // Check if it's escaped JSON and unescape if needed
                 int needs_unescape = (strstr(json_str, "\\\"") != NULL);
                 char *unescaped = NULL;
                 if (needs_unescape) {
                     unescaped = unescape_json_string(json_str);
                     if (unescaped) {
                         free(json_str);
                         json_str = unescaped;
                     }
                 }
                 
                 // Parse with jansson
                 json_error_t error;
                 json_t *root = json_loads(json_str, 0, &error);
                 free(json_str);
                 
                 if (root && json_is_object(root)) {
     struct MatchInfo match_info;
     initMatchInfo(&match_info);
     match_info.id = (*match_id_counter)++;
     
                     // Extract matchInfo object
                     json_t *match_info_obj = json_object_get(root, "matchInfo");
                     if (!match_info_obj) {
                         // Maybe root IS matchInfo
                         match_info_obj = root;
                     }
                     
                     if (json_is_object(match_info_obj)) {
                         // Extract all fields using jansson
                         match_info.id = get_json_integer(match_info_obj, "matchId");
                         if (match_info.id == 0) match_info.id = (*match_id_counter)++;
                         
                         const char *val;
                         if ((val = get_json_string(match_info_obj, "seriesName"))) {
                             free(match_info.series);
                             match_info.series = strdup(val);
                         }
                         if ((val = get_json_string(match_info_obj, "matchDesc"))) {
                             free(match_info.matchDesc);
                             match_info.matchDesc = strdup(val);
                         }
                         if ((val = get_json_string(match_info_obj, "status"))) {
                             free(match_info.status);
                             match_info.status = strdup(val);
                         }
                         if ((val = get_json_string(match_info_obj, "state"))) {
                             free(match_info.state);
                             match_info.state = strdup(val);
                         }
                         if ((val = get_json_string(match_info_obj, "matchFormat"))) {
                             free(match_info.matchType);
                             match_info.matchType = strdup(val);
                         }
                         match_info.currBatTeamId = get_json_integer(match_info_obj, "currBatTeamId");
                         
                         // DEBUG: Print what we actually extracted
                         #ifdef DEBUG_EXTRACTION
                         printf("\n[DEBUG] Extracted Match ID: %lld\n", match_info.id);
                         printf("[DEBUG] seriesName: %s\n", match_info.series && strlen(match_info.series) > 0 ? match_info.series : "(empty)");
                         printf("[DEBUG] matchDesc: %s\n", match_info.matchDesc && strlen(match_info.matchDesc) > 0 ? match_info.matchDesc : "(empty)");
                         printf("[DEBUG] status: %s\n", match_info.status && strlen(match_info.status) > 0 ? match_info.status : "(empty)");
                         printf("[DEBUG] state: %s\n", match_info.state && strlen(match_info.state) > 0 ? match_info.state : "(empty)");
                         printf("[DEBUG] matchFormat: %s\n", match_info.matchType && strlen(match_info.matchType) > 0 ? match_info.matchType : "(empty)");
                         printf("[DEBUG] currBatTeamId: %lld\n", match_info.currBatTeamId);
                         #endif
                         
                         // Extract team1
                         json_t *team1_obj = json_object_get(match_info_obj, "team1");
                         if (json_is_object(team1_obj)) {
                             if ((val = get_json_string(team1_obj, "teamName"))) {
                                 free(match_info.team1);
                                 match_info.team1 = strdup(val);
                                 #ifdef DEBUG_EXTRACTION
                                 printf("[DEBUG] team1.teamName: %s\n", val);
                                 #endif
                             }
                             match_info.team1Id = get_json_integer(team1_obj, "teamId");
                             #ifdef DEBUG_EXTRACTION
                             printf("[DEBUG] team1.teamId: %lld\n", match_info.team1Id);
                             #endif
                         } else {
                             #ifdef DEBUG_EXTRACTION
                             printf("[DEBUG] team1: NOT FOUND\n");
                             #endif
                         }
                         
                         // Extract team2
                         json_t *team2_obj = json_object_get(match_info_obj, "team2");
                         if (json_is_object(team2_obj)) {
                             if ((val = get_json_string(team2_obj, "teamName"))) {
                                 free(match_info.team2);
                                 match_info.team2 = strdup(val);
                                 #ifdef DEBUG_EXTRACTION
                                 printf("[DEBUG] team2.teamName: %s\n", val);
                                 #endif
                             }
                             match_info.team2Id = get_json_integer(team2_obj, "teamId");
                             #ifdef DEBUG_EXTRACTION
                             printf("[DEBUG] team2.teamId: %lld\n", match_info.team2Id);
                             #endif
                         } else {
                             #ifdef DEBUG_EXTRACTION
                             printf("[DEBUG] team2: NOT FOUND\n");
                             #endif
                         }
     
     // Extract venue
                         json_t *venue_obj = json_object_get(match_info_obj, "venueInfo");
                         if (json_is_object(venue_obj)) {
                             const char *ground = get_json_string(venue_obj, "ground");
                             const char *city = get_json_string(venue_obj, "city");
                             #ifdef DEBUG_EXTRACTION
                             printf("[DEBUG] venueInfo.ground: %s\n", ground ? ground : "(null)");
                             printf("[DEBUG] venueInfo.city: %s\n", city ? city : "(null)");
                             #endif
         if (ground || city) {
             free(match_info.venue);
             if (ground && city) {
                 match_info.venue = malloc(strlen(ground) + strlen(city) + 3);
                 if (match_info.venue) {
                     snprintf(match_info.venue, strlen(ground) + strlen(city) + 3, "%s, %s", ground, city);
                 }
             } else if (ground) {
                 match_info.venue = strdup(ground);
             } else if (city) {
                 match_info.venue = strdup(city);
             }
         }
                         } else {
                             #ifdef DEBUG_EXTRACTION
                             printf("[DEBUG] venueInfo: NOT FOUND\n");
                             #endif
                         }
                         
                         // Extract matchScore using jansson
                         parse_match_score_from_jansson(root, &match_info);
 
                         // Try to get Player of the Match from main JSON if present
                         // Common keys seen across feeds
                         json_t *awards = json_object_get(match_info_obj, "matchAwards");
                         const char *pom_name = NULL;
                         if (json_is_object(awards)) {
                             json_t *pom = json_object_get(awards, "playerOfTheMatch");
                             if (json_is_object(pom)) {
                                 pom_name = get_json_string(pom, "name");
                             }
                         }
                         if (!pom_name) {
                             json_t *summary = json_object_get(match_info_obj, "matchSummary");
                             if (json_is_object(summary)) {
                                 pom_name = get_json_string(summary, "playerOfTheMatch");
                                 if (!pom_name) pom_name = get_json_string(summary, "manOfTheMatch");
                             }
                         }
                         if (!pom_name) {
                             pom_name = get_json_string(match_info_obj, "playerOfTheMatch");
                             if (!pom_name) pom_name = get_json_string(match_info_obj, "manOfTheMatch");
                         }
                         if (pom_name && strlen(pom_name) > 0) {
                             free(match_info.playerOfMatch);
                             match_info.playerOfMatch = strdup(pom_name);
     }
     
     // Only add if we have team names
     if ((match_info.team1 && strlen(match_info.team1) > 0) || 
         (match_info.team2 && strlen(match_info.team2) > 0)) {
         if (!addMatch(list, match_info)) {
             freeMatchInfo(&match_info);
         }
     } else {
         freeMatchInfo(&match_info);
                         }
                     }
                     
                     // Cleanup: always decref root (json_object_get doesn't increment refcount)
                     json_decref(root);
                     return 1;
                 } else if (root) {
                     json_decref(root);
                 }
                 return 0;
             }
         }
         pos++;
     }
     
     return 0;
 }
 
/*
 * Parse match score from JSON using jansson (robust version that works for both live and archive pages)
 */
static void parse_match_score_from_jansson(json_t *match_obj, struct MatchInfo *match) {
    if (!match_obj || !json_is_object(match_obj)) return;

    json_t *match_score = json_object_get(match_obj, "matchScore");

    // If matchScore is missing or empty (common on archive pages), scan the JSON tree
    if (!json_is_object(match_score) || (match->team1_runs == 0 && match->team2_runs == 0)) {
        if (match->team1Id > 0 || match->team2Id > 0) {
            json_scan_for_team_totals(match_obj, match->team1Id, match->team2Id, match);
        }

        if ((match->team1_runs == 0 && match->team1_overs == 0.0) &&
            (match->team2_runs == 0 && match->team2_overs == 0.0)) {
            json_scan_totals_by_team_name(match_obj, match->team1, match->team2, match);
        }

        if ((match->team1_runs > 0 || match->team1_overs > 0.0) &&
            (!match->score1 || match->score1[0] == '\0')) {
            char buf[64];
            snprintf(buf, sizeof(buf), "%lld/%lld (%.1f Ov)",
                     match->team1_runs, match->team1_wickets, match->team1_overs);
            free(match->score1);
            match->score1 = strdup(buf);
        }
        if ((match->team2_runs > 0 || match->team2_overs > 0.0) &&
            (!match->score2 || match->score2[0] == '\0')) {
            char buf[64];
            snprintf(buf, sizeof(buf), "%lld/%lld (%.1f Ov)",
                     match->team2_runs, match->team2_wickets, match->team2_overs);
            free(match->score2);
            match->score2 = strdup(buf);
        }

        if (match->team1_runs > 0 || match->team2_runs > 0) {
            return;
        }
    }

    if (!json_is_object(match_score)) return;

    int is_completed = is_match_completed(match->status);
    char inngs1_str[64] = "";
    char inngs2_str[64] = "";
    long long inngs1_runs = 0, inngs2_runs = 0;
    long long inngs1_w = 0, inngs2_w = 0;
    double inngs1_ov = 0.0, inngs2_ov = 0.0;

    json_t *team1_score = json_object_get(match_score, "team1Score");
    if (json_is_object(team1_score)) {
        json_t *inngs1 = json_object_get(team1_score, "inngs1");
        if (json_is_object(inngs1)) {
            inngs1_runs = get_json_integer(inngs1, "runs");
            inngs1_w = get_json_integer(inngs1, "wickets");
            inngs1_ov = get_json_real(inngs1, "overs");
            if (inngs1_runs > 0 || inngs1_ov > 0 || inngs1_w > 0) {
                snprintf(inngs1_str, sizeof(inngs1_str),
                         "%lld/%lld (%.1f Ov)", inngs1_runs, inngs1_w, inngs1_ov);
            }
        }
        json_t *inngs2 = json_object_get(team1_score, "inngs2");
        if (json_is_object(inngs2)) {
            long long r2 = get_json_integer(inngs2, "runs");
            long long w2 = get_json_integer(inngs2, "wickets");
            double ov2 = get_json_real(inngs2, "overs");
            if (r2 > inngs1_runs) inngs1_runs = r2;
            if (w2 > inngs1_w) inngs1_w = w2;
            if (ov2 > inngs1_ov) inngs1_ov = ov2;
        }
        match->team1_runs = inngs1_runs;
        match->team1_wickets = inngs1_w;
        match->team1_overs = inngs1_ov;
        if (strlen(inngs1_str) > 0) {
            free(match->score1);
            match->score1 = strdup(inngs1_str);
        }
    }

    json_t *team2_score = json_object_get(match_score, "team2Score");
    if (json_is_object(team2_score)) {
        json_t *inngs1 = json_object_get(team2_score, "inngs1");
        if (json_is_object(inngs1)) {
            inngs2_runs = get_json_integer(inngs1, "runs");
            inngs2_w = get_json_integer(inngs1, "wickets");
            inngs2_ov = get_json_real(inngs1, "overs");
            if (inngs2_runs > 0 || inngs2_ov > 0 || inngs2_w > 0) {
                snprintf(inngs2_str, sizeof(inngs2_str),
                         "%lld/%lld (%.1f Ov)", inngs2_runs, inngs2_w, inngs2_ov);
            }
        }
        json_t *inngs2 = json_object_get(team2_score, "inngs2");
        if (json_is_object(inngs2)) {
            long long r2 = get_json_integer(inngs2, "runs");
            long long w2 = get_json_integer(inngs2, "wickets");
            double ov2 = get_json_real(inngs2, "overs");
            if (r2 > inngs2_runs) {
                inngs2_runs = r2;
                inngs2_w = w2;
                inngs2_ov = ov2;
                snprintf(inngs2_str, sizeof(inngs2_str),
                         "%lld/%lld (%.1f Ov)", inngs2_runs, inngs2_w, inngs2_ov);
            }
        }
        match->team2_runs = inngs2_runs;
        match->team2_wickets = inngs2_w;
        match->team2_overs = inngs2_ov;
        if (strlen(inngs2_str) > 0) {
            free(match->score2);
            match->score2 = strdup(inngs2_str);
        }
    }

    if (is_completed && strlen(inngs1_str) > 0 && strlen(inngs2_str) > 0) {
        char combined[128];
        snprintf(combined, sizeof(combined), "%s & %s", inngs1_str, inngs2_str);
        free(match->score1);
        match->score1 = strdup(combined);
    }
}
 
 /*
  * This function fetches and parses HTML data for the MATCH LIST.
  * It returns 1 on success, 0 on failure.
  */
 int fetch_and_parse_matches(CURL *curl_handle, const char *url, struct curl_slist *headers, struct MatchList *list) {
     struct MemoryStruct chunk;
     chunk.memory = malloc(1);  
     chunk.size = 0;
     
     if (!chunk.memory) {
         fprintf(stderr, "Failed to allocate memory\n");
         return 0;
     }
     
     // Set libcurl options (don't free old data yet - wait for successful fetch)
     curl_easy_setopt(curl_handle, CURLOPT_URL, url);
     curl_easy_setopt(curl_handle, CURLOPT_WRITEFUNCTION, WriteMemoryCallback);
     curl_easy_setopt(curl_handle, CURLOPT_WRITEDATA, (void *)&chunk);
     curl_easy_setopt(curl_handle, CURLOPT_HTTPHEADER, headers);
     curl_easy_setopt(curl_handle, CURLOPT_FOLLOWLOCATION, 1L);
     curl_easy_setopt(curl_handle, CURLOPT_USERAGENT, "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36");
     
     CURLcode res = curl_easy_perform(curl_handle);
 
     if(res != CURLE_OK) {
         fprintf(stderr, "curl_easy_perform() failed: %s\n", curl_easy_strerror(res));
         if (chunk.memory) free(chunk.memory);
         return 0;
     }
     
     // Check if we got any data
     if (!chunk.memory || chunk.size == 0) {
         fprintf(stderr, "No data received from server\n");
         if (chunk.memory) free(chunk.memory);
         return 0;
     }
     
     // Ensure null termination
     if (chunk.memory[chunk.size] != '\0') {
         char *new_mem = realloc(chunk.memory, chunk.size + 1);
         if (new_mem) {
             chunk.memory = new_mem;
             chunk.memory[chunk.size] = '\0';
         }
     }
     
     // Parse HTML - extract JSON embedded in HTML
     // Create a temporary list to avoid freeing old data on parse failure
     struct MatchList temp_list = { .matches = NULL, .count = 0 };
     int success = parse_json_matches_from_html(chunk.memory, &temp_list);
     
     if (chunk.memory) free(chunk.memory);
     
     if (success) {
         // Only free old data AFTER successful parse and swap
         freeMatchList(list);
         list->matches = temp_list.matches;
         list->count = temp_list.count;
         printf("Successfully parsed %zu cricket match(es)\n", list->count);
 #ifdef DEBUG_JSON_DUMP
         // Minimal debug: confirm whether any match already has POM from list JSON
         for (size_t i = 0; i < list->count; i++) {
             if (list->matches[i].playerOfMatch && strlen(list->matches[i].playerOfMatch) > 0) {
                 fprintf(stderr, "[DEBUG] Match %lld has POM in list JSON: %s\n", list->matches[i].id, list->matches[i].playerOfMatch);
             }
         }
 #endif
     } else {
         printf("No matches found in HTML. The HTML structure may have changed.\n");
         freeMatchList(&temp_list);
         // Don't free old data on parse failure - preserve existing matches
     }
     
     return success;
 }
 
 // --- JSON API scorecard parser ---
 static int parse_scorecard_from_json(const char *json_response, struct MatchInfo *match) {
     if (!json_response) return 0;
     json_error_t jerr;
     json_t *droot = json_loads(json_response, 0, &jerr);
     if (!droot) {
         fprintf(stderr, "Failed to parse JSON response from API: %s\n", jerr.text);
         return 0;
     }
 #ifdef DEBUG_JSON_DUMP
     fprintf(stderr, "[DEBUG] Detail JSON API root loaded. Top-level keys:\n");
     if (json_is_object(droot)) {
         void *iter = json_object_iter(droot);
         int count = 0;
         while (iter && count < 50) {
             const char *k = json_object_iter_key(iter);
             fprintf(stderr, "[DEBUG]  - %s\n", k ? k : "(null)");
             iter = json_object_iter_next(droot, iter);
             count++;
         }
     }
 #endif
 
     // Player of the Match
     const char *pom_name = json_find_string_recursive(droot, "playerOfTheMatch");
     if (!pom_name) pom_name = json_find_string_recursive(droot, "manOfTheMatch");
     if (pom_name && strlen(pom_name) > 0) {
         free(match->playerOfMatch);
         match->playerOfMatch = strdup(pom_name);
     }
 
     // mapps API: top-level innings array
     json_t *innings = json_object_get(droot, "innings");
     if (!json_is_array(innings)) innings = json_find_array_recursive(droot, "innings");
 
     long long highest_runs = -1; char *highest_runs_name = NULL;
     long long highest_wkts = -1; char *highest_wkts_name = NULL;
 
     if (json_is_array(innings)) {
         size_t inn_sz = json_array_size(innings);
         for (size_t i = 0; i < inn_sz; i++) {
             json_t *inning = json_array_get(innings, i);
             if (!json_is_object(inning)) continue;
 
             long long inn_team_id = get_json_integer(inning, "teamId");
             if (inn_team_id == match->team1Id) {
                 match->team1_runs = get_json_integer(inning, "runs");
                 match->team1_wickets = get_json_integer(inning, "wickets");
                 match->team1_overs = get_json_real(inning, "overs");
                 if (match->team1_runs > 0 || match->team1_overs > 0) {
                     char buf[64];
                     snprintf(buf, sizeof(buf), "%lld/%lld (%.1f Ov)", match->team1_runs, match->team1_wickets, match->team1_overs);
                     free(match->score1); match->score1 = strdup(buf);
                 }
             } else if (inn_team_id == match->team2Id) {
                 match->team2_runs = get_json_integer(inning, "runs");
                 match->team2_wickets = get_json_integer(inning, "wickets");
                 match->team2_overs = get_json_real(inning, "overs");
                 if (match->team2_runs > 0 || match->team2_overs > 0) {
                     char buf[64];
                     snprintf(buf, sizeof(buf), "%lld/%lld (%.1f Ov)", match->team2_runs, match->team2_wickets, match->team2_overs);
                     free(match->score2); match->score2 = strdup(buf);
                 }
             }
 
             // Batsmen for high score
             json_t *bats = json_object_get(inning, "batsmen");
             if (json_is_array(bats)) {
                 size_t bsz = json_array_size(bats);
                 for (size_t j = 0; j < bsz; j++) {
                     json_t *bat = json_array_get(bats, j);
                     long long r = get_json_integer(bat, "runs");
                     if (r > highest_runs) {
                         highest_runs = r;
                         const char *nm = get_json_string(bat, "name");
                         if (nm) { if (highest_runs_name) free(highest_runs_name); highest_runs_name = strdup(nm); }
                     }
                 }
             }
 
             // Bowlers for high wickets
             json_t *bowlers = json_object_get(inning, "bowlers");
             if (json_is_array(bowlers)) {
                 size_t wsz = json_array_size(bowlers);
                 for (size_t j = 0; j < wsz; j++) {
                     json_t *bow = json_array_get(bowlers, j);
                     long long wk = get_json_integer(bow, "wickets");
                     if (wk > highest_wkts) {
                         highest_wkts = wk;
                         const char *nm = get_json_string(bow, "name");
                         if (nm) { if (highest_wkts_name) free(highest_wkts_name); highest_wkts_name = strdup(nm); }
                     }
                 }
             }
         }
     }
 
     if (highest_runs_name && highest_runs >= 0) {
         char runs_str[128]; snprintf(runs_str, sizeof(runs_str), "%s (%lld runs)", highest_runs_name, highest_runs);
         free(match->highestRunScorer); match->highestRunScorer = strdup(runs_str); free(highest_runs_name);
     }
     if (highest_wkts_name && highest_wkts >= 0) {
         char wk_str[128]; snprintf(wk_str, sizeof(wk_str), "%s (%lld wickets)", highest_wkts_name, highest_wkts);
         free(match->highestWicketTaker); match->highestWicketTaker = strdup(wk_str); free(highest_wkts_name);
     }
 
     json_decref(droot);
     return 1;
 }
 
 // --- HTML scorecard parser ---
 static int parse_scorecard_from_html(const char *html, struct MatchInfo *match) {
     if (!html) return 0;
     const char *anchors[] = { "fullScorecard","scorecard","matchData","pageData","miniscore","miniScore","miniscoreJson","fullScorecardData", NULL };
     json_t *droot = NULL;
     for (int ai = 0; anchors[ai] && !droot; ai++) droot = find_and_parse_embedded_json(html, anchors[ai]);
     if (!droot) droot = find_and_parse_first_script_json(html);
     if (droot) {
         const char *pom_name = json_find_string_recursive(droot, "playerOfTheMatch");
         if (!pom_name) pom_name = json_find_string_recursive(droot, "manOfTheMatch");
         if (pom_name && strlen(pom_name) > 0) { free(match->playerOfMatch); match->playerOfMatch = strdup(pom_name); }
         long long highest_runs = -1; char *highest_runs_name = NULL;
         json_t *innings = json_find_array_recursive(droot, "innings");
         if (!json_is_array(innings)) innings = json_find_array_recursive(droot, "scorecard");
         if (json_is_array(innings)) {
             size_t inn_sz = json_array_size(innings);
             for (size_t i = 0; i < inn_sz; i++) {
                 json_t *inning = json_array_get(innings, i);
                 json_t *bats = json_object_get(inning, "batsmen");
                 if (!json_is_array(bats)) bats = json_object_get(inning, "batters");
                 if (!json_is_array(bats)) continue;
                 size_t bsz = json_array_size(bats);
                 for (size_t j = 0; j < bsz; j++) {
                     json_t *bat = json_array_get(bats, j);
                     long long runs = get_json_integer(bat, "runs");
             if (runs > highest_runs) {
                 highest_runs = runs;
                         const char *nm = get_json_string(bat, "name");
                         if (nm) { if (highest_runs_name) free(highest_runs_name); highest_runs_name = strdup(nm); }
                     }
                 }
             }
         }
     if (highest_runs_name && highest_runs >= 0) {
             char runs_str[128]; snprintf(runs_str, sizeof(runs_str), "%s (%lld runs)", highest_runs_name, highest_runs);
             free(match->highestRunScorer); match->highestRunScorer = strdup(runs_str); free(highest_runs_name);
         }
         long long highest_wkts = -1; char *highest_wkts_name = NULL;
         if (json_is_array(innings)) {
             size_t inn_sz = json_array_size(innings);
             for (size_t i = 0; i < inn_sz; i++) {
                 json_t *inning = json_array_get(innings, i);
                 json_t *bowlers = json_object_get(inning, "bowlers");
                 if (!json_is_array(bowlers)) bowlers = json_object_get(inning, "bowling");
                 if (!json_is_array(bowlers)) continue;
                 size_t wsz = json_array_size(bowlers);
                 for (size_t j = 0; j < wsz; j++) {
                     json_t *bow = json_array_get(bowlers, j);
                     long long wk = get_json_integer(bow, "wickets");
                     if (wk > highest_wkts) {
                         highest_wkts = wk;
                         const char *nm = get_json_string(bow, "name");
                         if (nm) { if (highest_wkts_name) free(highest_wkts_name); highest_wkts_name = strdup(nm); }
                     }
                 }
             }
         }
         if (highest_wkts_name && highest_wkts >= 0) {
             char wk_str[128]; snprintf(wk_str, sizeof(wk_str), "%s (%lld wickets)", highest_wkts_name, highest_wkts);
             free(match->highestWicketTaker); match->highestWicketTaker = strdup(wk_str); free(highest_wkts_name);
         }
         if (match->team1Id > 0 || match->team2Id > 0) json_scan_for_team_totals(droot, match->team1Id, match->team2Id, match);
         if ((match->team1_runs == 0 && match->team1_overs == 0.0) && (match->team2_runs == 0 && match->team2_overs == 0.0)) {
             json_scan_totals_by_team_name(droot, match->team1, match->team2, match);
         }
         json_decref(droot);
     }
     if (droot == NULL || (match->team1_runs == 0 && (!match->score1 || match->score1[0] == '\0'))) {
         #ifdef DEBUG_JSON_DUMP
         fprintf(stderr, "[DEBUG] Embedded JSON failed or yielded no scores. Attempting manual HTML scrape with common selectors.\n");
         // Unconditional first 2KB dump of the page for confirmation
         {
             size_t html_len_full = strlen(html);
             size_t dump_len_full = html_len_full > 2048 ? 2048 : html_len_full;
             fprintf(stderr, "\n--- HTML DUMP (first %zu bytes) ---\n", dump_len_full);
             fprintf(stderr, "%.*s\n", (int)dump_len_full, html);
             fprintf(stderr, "--- END HTML DUMP ---\n");
         }
         #endif
 
         const char *team1_name = match->team1;
         const char *team2_name = match->team2;
         char *score1_str = NULL;
         char *score2_str = NULL;
 
         // Helper lambda-like macros to parse a score string "R/W (X.X Ov)" into fields
         #define ASSIGN_SCORE_FIELDS(dst_score, dst_runs, dst_wkts, dst_overs, s) \
             do { \
                 if ((s) && strlen(s) > 0 && (strstr((s), "/") || strstr((s), "Ov"))) { \
                     if (dst_score) free(dst_score); \
                     dst_score = strdup(s); \
                     const char *pnum = s; \
                     while (*pnum && (*pnum < '0' || *pnum > '9')) pnum++; \
                     dst_runs = strtoll(pnum, NULL, 10); \
                     const char *wpos = strpbrk(s, "/-"); \
                     if (wpos) dst_wkts = strtoll(wpos + 1, NULL, 10); \
                     const char *opos = strchr(s, '('); \
                     if (opos) dst_overs = strtod(opos + 1, NULL); \
                 } \
             } while (0)
 
         // Strategy A: Find team name, then the next span with class cb-scrd-hdr-scr
         const char *t1_pos = (team1_name && *team1_name) ? strstr(html, team1_name) : NULL;
         if (t1_pos) {
             const char *t1_scr = strstr(t1_pos, "cb-scrd-hdr-scr");
             if (t1_scr) score1_str = extract_html_content(t1_scr, ">", "</span>");
         }
         const char *t2_pos = (team2_name && *team2_name) ? strstr(html, team2_name) : NULL;
         if (t2_pos) {
             const char *t2_scr = strstr(t2_pos, "cb-scrd-hdr-scr");
             if (t2_scr) score2_str = extract_html_content(t2_scr, ">", "</span>");
         }
 
         // Strategy B: If any score missing, scan generic live score columns cb-lv-scrs-col
         if (!score1_str || !score2_str) {
             const char *scan = html;
             char *found_scores[4] = {NULL, NULL, NULL, NULL};
             int fs_idx = 0;
             while ((scan = strstr(scan, "cb-lv-scrs-col")) != NULL && fs_idx < 4) {
                 char *val = extract_html_content(scan, ">", "</");
                 if (val && (strstr(val, "/") || strstr(val, "Ov"))) {
                     found_scores[fs_idx++] = val;
                 } else if (val) {
                     free(val);
                 }
                 scan++;
             }
             // Assign by order if still missing
             if (!score1_str && fs_idx > 0) { score1_str = found_scores[0]; found_scores[0] = NULL; }
             if (!score2_str && fs_idx > 1) { score2_str = found_scores[1]; found_scores[1] = NULL; }
             for (int i = 0; i < 4; i++) if (found_scores[i]) free(found_scores[i]);
         }
 
         // Strategy C: Look for total rows in scorecard items (cb-scrd-itms) containing "Total"
         if (!score1_str || !score2_str) {
             const char *scan = html;
             while ((scan = strstr(scan, "cb-scrd-itms")) != NULL) {
                 const char *row_end = strstr(scan, "</tr>");
                 if (!row_end) break;
                 // Extract a slice of the row
                 size_t slice_len = (size_t)(row_end - scan);
                 char *slice = (char*)malloc(slice_len + 1);
                 if (!slice) break;
                 strncpy(slice, scan, slice_len); slice[slice_len] = '\0';
                 if (strstr(slice, ">Total<") || strstr(slice, ">TOTAL<")) {
                     // Find last <td> value (often holds total like 210/7 (45.3 Ov))
                     const char *last_td = slice;
                     const char *pos = slice;
                     while ((pos = strstr(pos, "<td")) != NULL) { last_td = pos; pos += 3; }
                     if (last_td) {
                         char *val = extract_html_content(last_td, ">", "</td>");
                         if (val && (strstr(val, "/") || strstr(val, "Ov"))) {
                             if (!score1_str) { score1_str = val; val = NULL; }
                             else if (!score2_str) { score2_str = val; val = NULL; }
                         }
                         if (val) free(val);
                     }
                 }
                 free(slice);
                 scan = row_end + 5;
             }
         }
 
         // Apply parsed values
         if (score1_str) {
             ASSIGN_SCORE_FIELDS(match->score1, match->team1_runs, match->team1_wickets, match->team1_overs, score1_str);
             free(score1_str);
         }
         if (score2_str) {
             ASSIGN_SCORE_FIELDS(match->score2, match->team2_runs, match->team2_wickets, match->team2_overs, score2_str);
             free(score2_str);
         }
 
         // Strategy D: Heuristic scan near team names for patterns like "123/4 (45.2 Ov)"
         if ((!match->score1 || match->score1[0] == '\0') && team1_name && *team1_name) {
             const char *t1 = strstr(html, team1_name);
             if (t1) {
                 const char *win = t1;
                 const char *end = t1 + 800; // scan window
                 if (end > html + strlen(html)) end = html + strlen(html);
                 while (win && win < end) {
                     // look for "(XX.X Ov)"
                     const char *paren = strchr(win, '(');
                     if (!paren || paren >= end) break;
                     const char *ov = strstr(paren, "Ov");
                     const char *close = strchr(paren, ')');
                     if (ov && close && ov < close && close < end) {
                         // find runs before space before '('
                         const char *pre = paren;
                         while (pre > t1 && *pre != '>' && *pre != '\n') pre--;
                         if (pre < paren) {
                             // take slice from pre to close
                             size_t len = (size_t)(close - pre + 1);
                             char *cand = (char*)malloc(len + 1);
                             if (cand) {
                                 strncpy(cand, pre, len); cand[len] = '\0';
                                 // try to locate a number at start of cand
                                 const char *digits = cand;
                                 while (*digits && (*digits < '0' || *digits > '9')) digits++;
                                 if (*digits) {
                                     // trim trailing after ')'
                                     char *rparen = strchr((char*)digits, ')');
                                     if (rparen) *(rparen + 1) = '\0';
                                     if (strstr(digits, "/") || strstr(digits, "Ov")) {
                                         ASSIGN_SCORE_FIELDS(match->score1, match->team1_runs, match->team1_wickets, match->team1_overs, digits);
                                     }
                                 }
                                 free(cand);
                             }
                         }
                         break;
                     }
                     win = paren + 1;
                 }
             }
         }
         if ((!match->score2 || match->score2[0] == '\0') && team2_name && *team2_name) {
             const char *t2 = strstr(html, team2_name);
             if (t2) {
                 const char *win = t2;
                 const char *end = t2 + 800; // scan window
                 if (end > html + strlen(html)) end = html + strlen(html);
                 while (win && win < end) {
                     const char *paren = strchr(win, '(');
                     if (!paren || paren >= end) break;
                     const char *ov = strstr(paren, "Ov");
                     const char *close = strchr(paren, ')');
                     if (ov && close && ov < close && close < end) {
                         const char *pre = paren;
                         while (pre > t2 && *pre != '>' && *pre != '\n') pre--;
                         if (pre < paren) {
                             size_t len = (size_t)(close - pre + 1);
                             char *cand = (char*)malloc(len + 1);
                             if (cand) {
                                 strncpy(cand, pre, len); cand[len] = '\0';
                                 const char *digits = cand;
                                 while (*digits && (*digits < '0' || *digits > '9')) digits++;
                                 if (*digits) {
                                     char *rparen = strchr((char*)digits, ')');
                                     if (rparen) *(rparen + 1) = '\0';
                                     if (strstr(digits, "/") || strstr(digits, "Ov")) {
                                         ASSIGN_SCORE_FIELDS(match->score2, match->team2_runs, match->team2_wickets, match->team2_overs, digits);
                                     }
                                 }
                                 free(cand);
                             }
                         }
                         break;
                     }
                     win = paren + 1;
                 }
             }
         }
 
         #undef ASSIGN_SCORE_FIELDS
     }
     if (!(match->playerOfMatch && strlen(match->playerOfMatch) > 0)) {
         const char *pom_anchor = strstr(html, "Player of the Match");
         if (!pom_anchor) pom_anchor = strstr(html, "Man of the Match");
         if (pom_anchor) {
             const char *a_start = strstr(pom_anchor, "<a");
             if (a_start) {
                 const char *name_start = strchr(a_start, '>');
                 if (name_start) {
                     name_start++;
                     const char *name_end = strstr(name_start, "</a>");
                     if (name_end) {
                         int len = (int)(name_end - name_start);
                         if (len > 0 && len < 100) {
                             char pom_name[100];
                             strncpy(pom_name, name_start, len);
                             pom_name[len] = '\0';
                             strip_html_tags(pom_name);
                             if (strlen(pom_name) > 0) {
                                 free(match->playerOfMatch);
                                 match->playerOfMatch = strdup(pom_name);
                             }
                         }
                     }
                 }
             }
         }
     }

    if ((match->team1_runs > 0 || match->team1_overs > 0.0) && (!match->score1 || match->score1[0] == '\0')) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%lld/%lld (%.1f Ov)", match->team1_runs, match->team1_wickets, match->team1_overs);
        free(match->score1);
        match->score1 = strdup(buf);
    }
    if ((match->team2_runs > 0 || match->team2_overs > 0.0) && (!match->score2 || match->score2[0] == '\0')) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%lld/%lld (%.1f Ov)", match->team2_runs, match->team2_wickets, match->team2_overs);
        free(match->score2);
        match->score2 = strdup(buf);
    }
    return 1;
 }
 /*
  * Fetches and parses the detailed match scorecard from HTML
  */
 static int fetchMatchDetails(CURL *curl_handle, struct curl_slist *html_headers, long long match_id, struct MatchInfo *match) {
     struct MemoryStruct chunk;
     chunk.memory = malloc(1);
     chunk.size = 0;
     if (!chunk.memory) {
         fprintf(stderr, "Failed to allocate memory for chunk\n");
         return 0;
     }

     char detail_url[512];
     CURLcode res;

     snprintf(detail_url, sizeof(detail_url), "https://www.cricbuzz.com/live-cricket-scorecard/%lld", match_id);
     printf("Fetching details from HTML Page: %s\n", detail_url);

     curl_easy_setopt(curl_handle, CURLOPT_URL, detail_url);
     curl_easy_setopt(curl_handle, CURLOPT_HTTPHEADER, html_headers);
     curl_easy_setopt(curl_handle, CURLOPT_WRITEFUNCTION, WriteMemoryCallback);
     curl_easy_setopt(curl_handle, CURLOPT_WRITEDATA, (void *)&chunk);
     curl_easy_setopt(curl_handle, CURLOPT_FOLLOWLOCATION, 1L);
     curl_easy_setopt(curl_handle, CURLOPT_USERAGENT, "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36");
     curl_easy_setopt(curl_handle, CURLOPT_SSL_VERIFYPEER, 1L);
     curl_easy_setopt(curl_handle, CURLOPT_SSL_VERIFYHOST, 2L);
     curl_easy_setopt(curl_handle, CURLOPT_DNS_SERVERS, NULL);
     curl_easy_setopt(curl_handle, CURLOPT_RESOLVE, NULL);

     res = curl_easy_perform(curl_handle);

     if (res == CURLE_OK) {
         char *new_mem = realloc(chunk.memory, chunk.size + 1);
         if (!new_mem) {
             fprintf(stderr, "Out of memory (realloc failed)\n");
             free(chunk.memory);
             return 0;
         }
         chunk.memory = new_mem;
         chunk.memory[chunk.size] = '\0';

         int parse_ok = parse_scorecard_from_html(chunk.memory, match);
         free(chunk.memory);
         return parse_ok;
     }

     fprintf(stderr, "HTML fetch failed: %s\n", curl_easy_strerror(res));
     free(chunk.memory);
     return 0;
 }
 
 /*
  * This function finds a match by its ID in the list.
  * Returns a pointer to the match, or NULL if not found.
  */
 struct MatchInfo* find_match_by_id(struct MatchList *list, long long match_id) {
     for (size_t i = 0; i < list->count; i++) {
         if (list->matches[i].id == match_id) {
             return &list->matches[i];
         }
     }
     return NULL;
 }
 
 /*
  * URL encode a string for use in URLs
  * Returns a newly allocated string that must be freed by caller
  */
 static char* url_encode(const char *str) {
     if (!str) return NULL;
     
     size_t len = strlen(str);
     // Worst case: every character needs encoding (3 chars each)
     char *encoded = malloc(len * 3 + 1);
     if (!encoded) return NULL;
     
     size_t j = 0;
     for (size_t i = 0; i < len; i++) {
         unsigned char c = (unsigned char)str[i];
         if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || 
             (c >= '0' && c <= '9') || c == '-' || c == '_' || 
             c == '.' || c == '~') {
             encoded[j++] = c;
         } else if (c == ' ') {
             encoded[j++] = '+';
         } else {
             // URL encode: %XX
             encoded[j++] = '%';
             encoded[j++] = "0123456789ABCDEF"[c >> 4];
             encoded[j++] = "0123456789ABCDEF"[c & 0x0F];
         }
     }
     encoded[j] = '\0';
     return encoded;
 }
 
 /*
  * Extract match IDs from HTML links (fallback for search results)
  * Looks for patterns like /live-cricket-scorecard/12345 or /cricket-scores/12345
  */
 static void extract_match_ids_from_links(const char *html, struct MatchList *list) {
     if (!html) return;
     
     const char *pos = html;
     const char *patterns[] = {
         "/live-cricket-scorecard/",
         "/cricket-scores/",
         "/cricket-match/live-scores/",
         NULL
     };
     
     for (int p = 0; patterns[p] != NULL; p++) {
         pos = html;
         while ((pos = strstr(pos, patterns[p])) != NULL) {
             pos += strlen(patterns[p]);
             
             // Extract the number (match ID)
             const char *num_start = pos;
             while (*num_start >= '0' && *num_start <= '9') {
                 num_start++;
             }
             
             if (num_start > pos) {
                 size_t id_len = num_start - pos;
                 char id_str[64];
                 if (id_len < sizeof(id_str)) {
                     strncpy(id_str, pos, id_len);
                     id_str[id_len] = '\0';
                     
                     long long match_id = strtoll(id_str, NULL, 10);
                     if (match_id > 0) {
                         // Check if we already have this match
                         int found = 0;
                         for (size_t i = 0; i < list->count; i++) {
                             if (list->matches[i].id == match_id) {
                                 found = 1;
                                 break;
                             }
                         }
                         
                         if (!found) {
                             // Create a match entry with just the ID
                             struct MatchInfo match;
                             initMatchInfo(&match);
                             match.id = match_id;
                             addMatch(list, match);
                         }
                     }
                 }
             }
             
             pos = num_start;
         }
     }
 }
 
 /*
  * Search for matches on Cricbuzz using a search query
  * Returns 1 on success, 0 on failure
  */
static int search_matches(CURL *curl_handle, const char *search_query,
                          struct curl_slist *headers, struct MatchList *list) {
    (void)headers;
    if (!search_query || strlen(search_query) == 0) {
        return 0;
    }

    freeMatchList(list);

    int year = extract_year(search_query);
    if (!year) {
        printf("❌ No year found in query. Try including a year (e.g., 'India Sri Lanka 2011').\n");
        return 0;
    }

    char url[256];
    snprintf(url, sizeof(url), "https://www.cricbuzz.com/cricket-scorecard-archives/%d", year);
    printf("📅 Fetching archive for year %d...\n", year);
    printf("🔗 %s\n", url);

    struct MemoryStruct chunk = { malloc(1), 0 };
    if (!chunk.memory) {
        return 0;
    }

    curl_easy_setopt(curl_handle, CURLOPT_URL, url);
    curl_easy_setopt(curl_handle, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl_handle, CURLOPT_USERAGENT, "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36");
    curl_easy_setopt(curl_handle, CURLOPT_WRITEFUNCTION, WriteMemoryCallback);
    curl_easy_setopt(curl_handle, CURLOPT_WRITEDATA, &chunk);
    if (headers) {
        curl_easy_setopt(curl_handle, CURLOPT_HTTPHEADER, headers);
    }

    CURLcode res = curl_easy_perform(curl_handle);
    if (res != CURLE_OK) {
        fprintf(stderr, "❌ curl error: %s\n", curl_easy_strerror(res));
        free(chunk.memory);
        return 0;
    }

    char *tmp_mem = realloc(chunk.memory, chunk.size + 1);
    if (!tmp_mem) {
        free(chunk.memory);
        return 0;
    }
    chunk.memory = tmp_mem;
    chunk.memory[chunk.size] = '\0';

    char query_lower[128];
    tolower_str(query_lower, search_query, sizeof(query_lower));
    char query_copy[128];
    strncpy(query_copy, query_lower, sizeof(query_copy) - 1);
    query_copy[sizeof(query_copy) - 1] = '\0';

    char *tokens[20];
    int n_tokens = 0;
    char year_str[8];
    snprintf(year_str, sizeof(year_str), "%d", year);

    char *tok = strtok(query_copy, " \t\n");
    while (tok && n_tokens < 20) {
        if (strcmp(tok, "vs") != 0 && strcmp(tok, "and") != 0 &&
            strcmp(tok, "of") != 0 && strcmp(tok, "tour") != 0 &&
            strcmp(tok, year_str) != 0) {
            tokens[n_tokens++] = tok;
        }
        tok = strtok(NULL, " \t\n");
    }

    printf("🔍 Scanning archive for series...\n");
    char *pos = chunk.memory;
    int series_count = 0;
    struct { char name[256]; char link[256]; } series[50];

    while ((pos = strstr(pos, "/cricket-series/")) && series_count < 50) {
        char *href_end = strchr(pos, '"');
        if (!href_end) { pos++; continue; }
        int link_len = (int)(href_end - pos);
        if (link_len <= 0 || link_len >= (int)sizeof(series[series_count].link)) {
            pos++;
            continue;
        }
        strncpy(series[series_count].link, pos, link_len);
        series[series_count].link[link_len] = '\0';

        char *text_start = strchr(href_end, '>');
        if (!text_start) { pos = href_end + 1; continue; }
        text_start++;

        char *name_end = strstr(text_start, "</a>");
        if (!name_end) { pos = text_start; continue; }
        int text_len = (int)(name_end - text_start);
        if (text_len <= 0 || text_len >= (int)sizeof(series[series_count].name)) {
            pos = name_end;
            continue;
        }
        strncpy(series[series_count].name, text_start, text_len);
        series[series_count].name[text_len] = '\0';
        strip_html_tags(series[series_count].name);

        char name_l[256];
        tolower_str(name_l, series[series_count].name, sizeof(name_l));

        bool all_found;
        if (n_tokens == 0) {
            all_found = true;
        } else {
            all_found = true;
            for (int i = 0; i < n_tokens; i++) {
                if (strstr(name_l, tokens[i]) == NULL) {
                    all_found = false;
                    break;
                }
            }
        }

        if (all_found) {
            series_count++;
        }
        pos = name_end;
    }

    free(chunk.memory);

    if (series_count == 0) {
        printf("❌ No matching series found in %d archive.\n", year);
        return 0;
    }

    printf("✅ Found %d matching series in %d:\n", series_count, year);
    for (int i = 0; i < series_count; i++) {
        printf("%2d. %s\n", i + 1, series[i].name);
    }
    printf("--------------------------------------------------\n");

    int choice = 0;

    if (series_count == 1) {
        printf("Only one series found, auto-selecting...\n");
        choice = 1;
    } else {
        printf("Select a series (1-%d): ", series_count);
        if (scanf("%d", &choice) != 1 || choice < 1 || choice > series_count) {
            printf("Invalid choice.\n");
            return 0;
        }
        int ch;
        while ((ch = getchar()) != '\n' && ch != EOF) {}
    }

    char series_url[512];
    snprintf(series_url, sizeof(series_url),
             "https://www.cricbuzz.com%s", series[choice - 1].link);
    printf("\n📖 Fetching matches for: %s\n", series[choice - 1].name);
    printf("🔗 %s\n", series_url);

    chunk.memory = malloc(1);
    chunk.size = 0;
    if (!chunk.memory) {
        return 0;
    }

    curl_easy_setopt(curl_handle, CURLOPT_URL, series_url);
    curl_easy_setopt(curl_handle, CURLOPT_WRITEFUNCTION, WriteMemoryCallback);
    curl_easy_setopt(curl_handle, CURLOPT_WRITEDATA, &chunk);
    curl_easy_setopt(curl_handle, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl_handle, CURLOPT_USERAGENT, "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36");
    if (headers) {
        curl_easy_setopt(curl_handle, CURLOPT_HTTPHEADER, headers);
    }

    res = curl_easy_perform(curl_handle);
    if (res != CURLE_OK) {
        fprintf(stderr, "❌ curl error: %s\n", curl_easy_strerror(res));
        free(chunk.memory);
        return 0;
    }

    tmp_mem = realloc(chunk.memory, chunk.size + 1);
    if (!tmp_mem) {
        free(chunk.memory);
        return 0;
    }
    chunk.memory = tmp_mem;
    chunk.memory[chunk.size] = '\0';

    pos = chunk.memory;
    freeMatchList(list);

    parse_json_matches_from_html(chunk.memory, list);

    if (list->count == 0) {
        printf("🔍 JSON parsing found no matches. Falling back to simple HTML link scan...\n");
        const char *html_pos = chunk.memory;
        while (html_pos < chunk.memory + chunk.size && list->count < 100) {
            const char *anchor = NULL;
            const char *match_link = strstr(html_pos, "/cricket-match/");
            const char *scorecard_link = strstr(html_pos, "/live-cricket-scorecard/");
            if (match_link && (!scorecard_link || match_link < scorecard_link)) {
                html_pos = match_link;
                anchor = "/cricket-match/";
            } else if (scorecard_link) {
                html_pos = scorecard_link;
                anchor = "/live-cricket-scorecard/";
            } else {
                break;
            }

            char *end = strchr(html_pos, '"');
            if (!end) {
                html_pos++;
                continue;
            }
            int link_len = (int)(end - html_pos);
            if (link_len <= 0 || link_len >= 512) {
                html_pos = end + 1;
                continue;
            }

            char relative_url[512];
            memcpy(relative_url, html_pos, link_len);
            relative_url[link_len] = '\0';

            long long match_id = 0;
            const char *id_start = html_pos + strlen(anchor);
            if (id_start && isdigit((unsigned char)id_start[0])) {
                match_id = strtoll(id_start, NULL, 10);
            }
            if (match_id <= 0) {
                html_pos = end + 1;
                continue;
            }

            char *name_start = strchr(end, '>');
            if (!name_start) {
                html_pos = end + 1;
                continue;
            }
            name_start++;
            char *name_end = strstr(name_start, "</a>");
            if (!name_end) {
                html_pos = name_start;
                continue;
            }
            int name_len = (int)(name_end - name_start);
            if (name_len <= 0) {
                html_pos = name_end + 4;
                continue;
            }
            if (name_len > 255) name_len = 255;

            char description[256];
            memcpy(description, name_start, name_len);
            description[name_len] = '\0';
            strip_html_tags(description);

            struct MatchInfo match;
            initMatchInfo(&match);
            match.id = match_id;

            free(match.team1);
            match.team1 = strdup(description);
            free(match.series);
            match.series = strdup(series[choice - 1].name);
            free(match.status);
            match.status = strdup("Archive match");

            if (!addMatch(list, match)) {
                freeMatchInfo(&match);
            }
            html_pos = name_end + 4;
        }
    }

    // --- START: Series filtering ---
    if (list->count > 0) {
        struct MatchList filtered_list = { .matches = NULL, .count = 0 };

        char series_name_lower[256];
        tolower_str(series_name_lower, series[choice - 1].name, sizeof(series_name_lower));

        char *comma = strchr(series_name_lower, ',');
        char year_tok[8];
        snprintf(year_tok, sizeof(year_tok), "%d", year);
        char *year_pos = strstr(series_name_lower, year_tok);

        if (comma && (!year_pos || comma < year_pos)) {
            *comma = '\0';
        } else if (year_pos) {
            *(year_pos + 4) = '\0';
        }
        trim_whitespace(series_name_lower);

        for (size_t i = 0; i < list->count; i++) {
            bool keep = false;
            if (list->matches[i].series && list->matches[i].series[0] != '\0') {
                char match_series_lower[256];
                tolower_str(match_series_lower, list->matches[i].series, sizeof(match_series_lower));
                if (strstr(match_series_lower, series_name_lower)) {
                    keep = true;
                }
            }

            if (keep) {
                addMatch(&filtered_list, list->matches[i]);
                memset(&list->matches[i], 0, sizeof(struct MatchInfo));
            }
        }

        for (size_t i = 0; i < list->count; i++) {
            freeMatchInfo(&list->matches[i]);
        }
        free(list->matches);

        list->matches = filtered_list.matches;
        list->count = filtered_list.count;
    }
    // --- END: Series filtering ---

    free(chunk.memory);

    if (list->count > 0) {
        printf("✅ Found %zu matches in this series.\n", list->count);
        return 1;
    } else {
        printf("❌ No matches found inside this series.\n");
        return 0;
    }
}
   
   int main(void)
   {
     CURL *curl_handle;
     struct MatchList all_matches = { .matches = NULL, .count = 0 };
     struct curl_slist *headers = NULL;
 
     // --- PART 1: Initialize libcurl & Headers ---
     curl_global_init(CURL_GLOBAL_ALL);
     curl_handle = curl_easy_init();
     
     if (!curl_handle) {
       fprintf(stderr, "Failed to initialize curl handle\n");
       curl_global_cleanup();
       return 1;
     }
 
     // Set up headers for HTML scraping
     headers = curl_slist_append(headers, "Accept: text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8");
     headers = curl_slist_append(headers, "Accept-Language: en-US,en;q=0.5");
     headers = curl_slist_append(headers, "Connection: keep-alive");
     headers = curl_slist_append(headers, "Upgrade-Insecure-Requests: 1");
 
     // Use Cricbuzz HTML page
     const char *url = "https://www.cricbuzz.com/cricket-match/live-scores";
    
     printf("Fetching data from: %s\n", url);
     printf("--------------------------------------------------\n");
 
    // --- PART 2: Perform Initial Fetch & Parse (optional) ---
    // Try to fetch matches, but don't fail if it doesn't work
    int has_match_list = 0;
    if (fetch_and_parse_matches(curl_handle, url, headers, &all_matches)) {
        has_match_list = (all_matches.count > 0);
    }
    
    // --- PART 3: DISPLAY MENU OPTIONS ---
    printf("\n==================================================\n");
    printf("           CRICKET MATCH VIEWER\n");
    printf("==================================================\n\n");
    printf("Choose an option:\n");
    printf("  1. View matches from list (Live/Recent)\n");
    printf("  2. Search for matches (e.g., \"india sri lanka 2011\")\n");
    printf("\nEnter your choice (1 or 2): ");
    
    int menu_choice = 0;
    if (scanf(" %d", &menu_choice) != 1 || (menu_choice != 1 && menu_choice != 2)) {
        printf("\nInvalid choice. Exiting.\n");
        goto cleanup;
    }
    
    struct MatchInfo *selected = NULL;
    long long selected_id = 0;
    
    if (menu_choice == 2) {
        // --- OPTION 2: Search for matches ---
        printf("\nEnter your search query (e.g., \"india sri lanka 2011\", \"world cup 2023\", etc.): ");
        
        // Clear any remaining input
        int c;
        while ((c = getchar()) != '\n' && c != EOF);
        
        char search_query[512];
        if (fgets(search_query, sizeof(search_query), stdin) != NULL) {
            // Remove trailing newline
            size_t len = strlen(search_query);
            if (len > 0 && search_query[len - 1] == '\n') {
                search_query[len - 1] = '\0';
            }
            
            // Trim leading/trailing whitespace
            char *start = search_query;
            while (*start == ' ' || *start == '\t' || *start == '\n' || *start == '\r') {
                start++;
            }
            
            // Find end of string
            char *end = search_query + strlen(search_query) - 1;
            while (end >= start && (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')) {
                *end = '\0';
                end--;
            }
            
            if (strlen(start) > 0) {
                // Clear existing matches and search
                freeMatchList(&all_matches);
                all_matches.matches = NULL;
                all_matches.count = 0;
                
                if (search_matches(curl_handle, start, headers, &all_matches)) {
                    has_match_list = (all_matches.count > 0);
                } else {
                    printf("\nSearch failed. Please try again.\n");
                    goto cleanup;
                }
            } else {
                printf("\nEmpty search query. Exiting.\n");
                goto cleanup;
            }
        } else {
            printf("\nFailed to read search query. Exiting.\n");
            goto cleanup;
        }
        
        // After search, continue to display results (fall through to option 1 logic)
        if (!has_match_list || all_matches.count == 0) {
            goto cleanup;
        }
    }
    
    // --- OPTION 1: View matches from list (or search results) ---
    if (!has_match_list || all_matches.count == 0) {
        printf("\nNo matches found.\n");
        if (menu_choice == 2) {
            printf("Try a different search query with different keywords.\n");
        } else {
            printf("You can search for matches by choosing option 2.\n");
        }
        goto cleanup;
    }
    
    printf("\n==================================================\n");
    if (menu_choice == 2) {
        printf("           SEARCH RESULTS\n");
    } else {
        printf("           CRICKET MATCHES (HTML Scraping)\n");
    }
    printf("==================================================\n\n");
    
    // Display Live/Upcoming matches
    size_t match_num = 1;
    int has_live = 0;
    
    for (size_t i = 0; i < all_matches.count; i++) {
        if (!is_match_completed(all_matches.matches[i].status)) {
            if (!has_live) {
                printf("--- UPCOMING & LIVE MATCHES ---\n\n");
                has_live = 1;
            }
            printf("[%zu] ", match_num++);
            printf("%s vs %s\n", all_matches.matches[i].team1, all_matches.matches[i].team2);
            printf("     Status: %s\n\n", all_matches.matches[i].status);
        }
    }
    
    // Display Completed/Past matches
    int has_completed = 0;
    for (size_t i = 0; i < all_matches.count; i++) {
        if (is_match_completed(all_matches.matches[i].status) ||
            is_match_completed(all_matches.matches[i].state)) {
            if (!has_completed) {
                if (has_live) {
                    printf("\n--- RECENT COMPLETED MATCHES ---\n\n");
                } else {
                    printf("--- RECENT COMPLETED MATCHES ---\n\n");
                }
                has_completed = 1;
            }
            printf("[%zu] ", match_num++);
            printf("%s vs %s\n", all_matches.matches[i].team1, all_matches.matches[i].team2);
            printf("     Status: %s\n", all_matches.matches[i].status);
            printf("     %s: %s\n", all_matches.matches[i].team1, strlen(all_matches.matches[i].score1) > 0 ? all_matches.matches[i].score1 : "N/A");
            printf("     %s: %s\n\n", all_matches.matches[i].team2, strlen(all_matches.matches[i].score2) > 0 ? all_matches.matches[i].score2 : "N/A");
        }
    }
 
    // --- PART 4: GET USER'S CHOICE ---
    int choice = 0;
    printf("==================================================\n");
    printf("Enter match number to see details (1-%zu): ", match_num - 1);
          
          if (scanf(" %d", &choice) == 1) {
              if (choice > 0 && (size_t)choice < match_num) {
                  
                  selected = NULL;
                  size_t current_num = 1;
 
                  // Find the selected match in the list
                  for (size_t i = 0; i < all_matches.count; i++) {
                      if (!is_match_completed(all_matches.matches[i].status)) {
                          if (current_num == (size_t)choice) {
                              selected = &all_matches.matches[i];
                              break;
                          }
                          current_num++;
                      }
                  }
                  if (selected == NULL) {
                      for (size_t i = 0; i < all_matches.count; i++) {
                          if (is_match_completed(all_matches.matches[i].status) ||
                              is_match_completed(all_matches.matches[i].state)) {
                              if (current_num == (size_t)choice) {
                                  selected = &all_matches.matches[i];
                                  break;
                              }
                              current_num++;
                          }
                      }
                  }
 
                 if (selected) {
                     // --- PART 5: FETCH DETAILS & LIVE UPDATE LOOP ---
                     
                     // CRITICAL: Save ID immediately - selected pointer will become invalid after fetch
                     long long selected_id = selected->id;
                     
                     // Fetch details using the current selected match (before it becomes invalid)
                     fetchMatchDetails(curl_handle, headers, selected_id, selected);
 
                     if (is_match_upcoming(selected->status)) {
                         printf("\nThis match has not started yet.\n");
                         printMatchDetails(selected);
 
                     } else if (is_match_completed(selected->status)) {
                         printf("\nThis match is already completed.\n");
                         printMatchDetails(selected);
                         
                     } else {
                         // Match is LIVE, start the update loop
                         char *saved_pom = selected->playerOfMatch ? strdup(selected->playerOfMatch) : NULL;
                         char *saved_runs = selected->highestRunScorer ? strdup(selected->highestRunScorer) : NULL;
                         char *saved_wkts = selected->highestWicketTaker ? strdup(selected->highestWicketTaker) : NULL;
                         
                         char *prev_score1 = selected->score1 ? strdup(selected->score1) : NULL;
                         char *prev_score2 = selected->score2 ? strdup(selected->score2) : NULL;
                         char *prev_status = selected->status ? strdup(selected->status) : NULL;
                         
                         long long prev_team1_runs = selected->team1_runs;
                         long long prev_team1_wickets = selected->team1_wickets;
                         double prev_team1_overs = selected->team1_overs;
                         long long prev_team2_runs = selected->team2_runs;
                         long long prev_team2_wickets = selected->team2_wickets;
                         double prev_team2_overs = selected->team2_overs;
                         
                         printf("\n--- LIVE SCORE UPDATE (Press Ctrl+C to quit) ---\n");
                         printMatchDetails(selected);
                         
                         while (1) {
                             printf("\n...checking for updates (every 30s)...\n");
                             sleep(30);
 
                             if (!fetch_and_parse_matches(curl_handle, url, headers, &all_matches)) {
                                 printf("Failed to get update, retrying in 30s...\n");
                                 continue;
                             }
                             
                             struct MatchInfo *updated_match = find_match_by_id(&all_matches, selected_id);
                             
                             if (updated_match == NULL) {
                                 printf("\033[H\033[J"); // Clear screen (portable ANSI escape)
                                 printf("\n==================================================\n");
                                 printf("Match has likely finished and is no longer on the live feed.\n");
                                 printf("Exiting live update.\n");
                                 printf("==================================================\n");
                                 if (saved_pom) free(saved_pom);
                                 if (saved_runs) free(saved_runs);
                                 if (saved_wkts) free(saved_wkts);
                                 if (prev_score1) free(prev_score1);
                                 if (prev_score2) free(prev_score2);
                                 if (prev_status) free(prev_status);
                                 break;
                             }
                             
                             int score1_changed = 0, score2_changed = 0, status_changed = 0;
                             
                             int team1_progress = (updated_match->team1_runs > prev_team1_runs) ||
                                                 (updated_match->team1_wickets > prev_team1_wickets) ||
                                                 (updated_match->team1_overs > prev_team1_overs);
                             int team1_same_or_better = (updated_match->team1_runs >= prev_team1_runs) &&
                                                        (updated_match->team1_wickets >= prev_team1_wickets) &&
                                                        (updated_match->team1_overs >= prev_team1_overs);
                             
                             int team2_progress = (updated_match->team2_runs > prev_team2_runs) ||
                                                 (updated_match->team2_wickets > prev_team2_wickets) ||
                                                 (updated_match->team2_overs > prev_team2_overs);
                             int team2_same_or_better = (updated_match->team2_runs >= prev_team2_runs) &&
                                                        (updated_match->team2_wickets >= prev_team2_wickets) &&
                                                        (updated_match->team2_overs >= prev_team2_overs);
                             
                             if (team1_same_or_better && (team1_progress || prev_team1_runs == 0)) {
                                 score1_changed = 1;
                             }
                             if (team2_same_or_better && (team2_progress || prev_team2_runs == 0)) {
                                 score2_changed = 1;
                             }
                             
                             if (prev_status == NULL || updated_match->status == NULL) {
                                 status_changed = (prev_status != updated_match->status);
                             } else {
                                 status_changed = (strcmp(prev_status, updated_match->status) != 0);
                             }
                             
                             if ((score1_changed || score2_changed || status_changed) && team1_same_or_better && team2_same_or_better) {
                                 if (prev_score1) free(prev_score1);
                                 if (prev_score2) free(prev_score2);
                                 if (prev_status) free(prev_status);
                                 prev_score1 = updated_match->score1 ? strdup(updated_match->score1) : NULL;
                                 prev_score2 = updated_match->score2 ? strdup(updated_match->score2) : NULL;
                                 prev_status = updated_match->status ? strdup(updated_match->status) : NULL;
                                 
                                 if (team1_same_or_better) {
                                     prev_team1_runs = updated_match->team1_runs;
                                     prev_team1_wickets = updated_match->team1_wickets;
                                     prev_team1_overs = updated_match->team1_overs;
                                 }
                                 if (team2_same_or_better) {
                                     prev_team2_runs = updated_match->team2_runs;
                                     prev_team2_wickets = updated_match->team2_wickets;
                                     prev_team2_overs = updated_match->team2_overs;
                                 }
                                 
                                 printf("\033[H\033[J"); // Clear screen (portable ANSI escape)
                                 printf("--- LIVE SCORE UPDATE (Press Ctrl+C to quit) ---\n");
                                 
                                 if (saved_pom) {
                                     free(updated_match->playerOfMatch);
                                     updated_match->playerOfMatch = strdup(saved_pom);
                                 }
                                 if (saved_runs) {
                                     free(updated_match->highestRunScorer);
                                     updated_match->highestRunScorer = strdup(saved_runs);
                                 }
                                 if (saved_wkts) {
                                     free(updated_match->highestWicketTaker);
                                     updated_match->highestWicketTaker = strdup(saved_wkts);
                                 }
                                 
                                 printMatchDetails(updated_match);
                             }
 
                             if (updated_match && is_match_completed(updated_match->status)) {
                                 if (!(score1_changed || score2_changed || status_changed)) {
                                     printf("\033[H\033[J"); // Clear screen (portable ANSI escape)
                                     printf("--- LIVE SCORE UPDATE (Press Ctrl+C to quit) ---\n");
                                     if (saved_pom) {
                                         free(updated_match->playerOfMatch);
                                         updated_match->playerOfMatch = strdup(saved_pom);
                                     }
                                     if (saved_runs) {
                                         free(updated_match->highestRunScorer);
                                         updated_match->highestRunScorer = strdup(saved_runs);
                                     }
                                     if (saved_wkts) {
                                         free(updated_match->highestWicketTaker);
                                         updated_match->highestWicketTaker = strdup(saved_wkts);
                                     }
                                     printMatchDetails(updated_match);
                                 }
                                 printf("\nMatch has completed.\n");
                                 if (saved_pom) free(saved_pom);
                                 if (saved_runs) free(saved_runs);
                                 if (saved_wkts) free(saved_wkts);
                                 if (prev_score1) free(prev_score1);
                                 if (prev_score2) free(prev_score2);
                                 if (prev_status) free(prev_status);
                                 break;
                             }
                         }
                     }
                  } else {
                      printf("\nInvalid choice. Please run the program again.\n");
                  }
              } else {
                  printf("\nInvalid choice. Please run the program again.\n");
              }
          } else {
              printf("\nInvalid input. Please enter a number.\n");
          }
 
    // --- PART 6: CLEANUP ---
  cleanup:
    freeMatchList(&all_matches);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl_handle);
    curl_global_cleanup();
   
    return 0;
  }
 
 