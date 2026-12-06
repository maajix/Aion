// Behaviour tests for the inline "#goal" grammar in src/GoalToken.mjs:
// autocomplete queries, suggestion filtering, completion and goal resolution
// including archived goals, ambiguous prefixes, fallbacks and regex-sensitive titles.
import QtQuick
import QtTest
import "../../src/GoalToken.mjs" as Token

TestCase {
    name: "GoalToken"

    property var goals: []
    property int workId: 1
    property int workoutId: 2
    property int homeId: 3
    property int archiveId: 4

    function init() {
        goals = [
            {id: workId, title: "Work", archived: false},
            {id: workoutId, title: "Workout", archived: false},
            {id: homeId, title: "Home", archived: false},
            {id: archiveId, title: "Old job", archived: true}
        ]
    }

    // --- query() -----------------------------------------------------------

    function test_query_noHash_returnsNull() {
        compare(Token.query("buy milk"), null)
        compare(Token.query(""), null)
        compare(Token.query("no hash at all"), null)
    }

    function test_query_activeToken_data() {
        return [
            {tag: "bare hash", raw: "#", expected: ""},
            {tag: "prefix", raw: "#wo", expected: "wo"},
            {tag: "lowercased", raw: "#WORK", expected: "work"},
            {tag: "after text", raw: "buy #mil", expected: "mil"},
            {tag: "last hash wins", raw: "#a #ca", expected: "ca"},
            {tag: "double hash", raw: "##", expected: ""},
            {tag: "trailing spaces trimmed", raw: "#wo  ", expected: "wo"},
            {tag: "inner spaces kept", raw: "#wo rk", expected: "wo rk"},
            {tag: "empty between hashes", raw: "old #new #", expected: ""},
            {tag: "unicode prefix", raw: "#Üb", expected: "üb"}
        ]
    }

    function test_query_activeToken(data) {
        compare(Token.query(data.raw), data.expected)
    }

    // --- suggestions() -----------------------------------------------------

    function test_suggestions_substringFiltering() {
        var wo = Token.suggestions(goals, "wo")
        compare(wo.length, 2)
        compare(wo[0].title, "Work")
        compare(wo[1].title, "Workout")
        compare(Token.suggestions(goals, "hom").length, 1)
        compare(Token.suggestions(goals, "zzz").length, 0)
    }

    function test_suggestions_emptyQueryListsAllActive() {
        var all = Token.suggestions(goals, "")
        compare(all.length, 3)
        for (var i = 0; i < all.length; ++i)
            verify(all[i].title !== "Old job", "archived goals must not be suggested")
    }

    function test_suggestions_exactMatchHidesDropdown() {
        // A prefix shared with several goals keeps the list open…
        compare(Token.suggestions(goals, "work").length, 2)
        // …a single goal typed out completely closes it…
        compare(Token.suggestions(goals, "home").length, 0)
        // …but a unique non-exact prefix stays.
        compare(Token.suggestions(goals, "worko").length, 1)
    }

    function test_suggestions_ignoreArchived() {
        compare(Token.suggestions(goals, "job").length, 0)
        var revived = goals.map(function (goal) {
            return {id: goal.id, title: goal.title, archived: false}
        })
        compare(Token.suggestions(revived, "job").length, 1)
    }

    function test_suggestions_caseInsensitive() {
        compare(Token.suggestions(goals, "WORK").length, 2)
        compare(Token.suggestions([{id: 9, title: "Übung", archived: false}], "üb").length, 1)
    }

    // --- complete() --------------------------------------------------------

    function test_complete_replacesOpenToken() {
        compare(Token.complete("buy #wo", goals[0]), "buy #Work")
        compare(Token.complete("#wo", goals[0]), "#Work")
        compare(Token.complete("#a #ca", goals[2]), "#a #Home")
        // Only the open token is touched; earlier hashes stay intact.
        compare(Token.complete("keep #this add #ho", goals[2]), "keep #this add #Home")
    }

    function test_complete_treatsDollarPatternsLiterally() {
        // Titles containing "$&" or "$1" must not be expanded by String.replace.
        var goal = {id: 9, title: "Save $& money", archived: false}
        compare(Token.complete("#save ", goal), "#Save $& money")
    }

    // --- resolve() ---------------------------------------------------------

    function test_resolve_trailingExactMatch() {
        var result = Token.resolve("fix #work", goals, 0)
        compare(result.title, "fix")
        compare(result.goal, workId)
        // Case does not matter and surrounding spaces are trimmed.
        result = Token.resolve("ship it #WORK ", goals, 0)
        compare(result.title, "ship it")
        compare(result.goal, workId)
    }

    function test_resolve_unmatchedTokenStaysInTitle() {
        var result = Token.resolve("fix #xyz", goals, 0)
        compare(result.title, "fix #xyz")
        compare(result.goal, 0)
        // Archived goals never resolve even when the name matches exactly.
        result = Token.resolve("quit #old job", goals, 0)
        compare(result.goal, 0)
    }

    function test_resolve_bareNameResolvesWithEmptyTitle() {
        var result = Token.resolve("#work", goals, 0)
        compare(result.title, "")
        compare(result.goal, workId)
    }

    function test_resolve_leadingGoalName() {
        var result = Token.resolve("#Work buy milk", goals, 0)
        compare(result.title, "buy milk")
        compare(result.goal, workId)
        // Requires whitespace after the name; a longer goal wins over a prefix.
        result = Token.resolve("#workout lift", goals, 0)
        compare(result.title, "lift")
        compare(result.goal, workoutId)
        // No trailing whitespace means no leading match; the token stays in the title.
        result = Token.resolve("#Work", goals, 42)
        compare(result.goal, workId)   // resolved by the exact trailing branch instead
        compare(result.title, "")
    }

    function test_resolve_longestLeadingNameWins() {
        var overlapping = [
            {id: 10, title: "Art", archived: false},
            {id: 11, title: "Arts", archived: false}
        ]
        // "#arts x" must pick "Arts", not the shorter prefix.
        var result = Token.resolve("#arts x", overlapping, 0)
        compare(result.goal, 11)
        compare(result.title, "x")
        result = Token.resolve("#art x", overlapping, 0)
        compare(result.goal, 10)
        compare(result.title, "x")
    }

    function test_resolve_fallbackOnlyWithoutToken() {
        // The fallback goal applies to plain text only…
        var result = Token.resolve("buy milk", goals, homeId)
        compare(result.title, "buy milk")
        compare(result.goal, homeId)
        // …to active goals…
        result = Token.resolve("buy milk", goals, archiveId)
        compare(result.goal, 0)
        // …and never overrides a typed but unmatched token.
        result = Token.resolve("buy #xyz milk", goals, homeId)
        compare(result.goal, 0)
        compare(result.title, "buy #xyz milk")
    }

    function test_resolve_explicitZeroFallback() {
        var result = Token.resolve("nothing here", goals, 0)
        compare(result.title, "nothing here")
        compare(result.goal, 0)
    }

    function test_resolve_unicodeAndPunctuation() {
        var tricky = [{id: 7, title: "Übung – Mathe", archived: false}]
        var result = Token.resolve("do #übung – mathe", tricky, 0)
        compare(result.goal, 7)
        compare(result.title, "do")
        result = Token.resolve("#Übung – Mathe tonight", tricky, 0)
        compare(result.goal, 7)
        compare(result.title, "tonight")
    }
}
