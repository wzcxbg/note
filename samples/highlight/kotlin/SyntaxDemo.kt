package demo.highlight

import java.time.LocalDate

data class Article(
    val title: String,
    val tags: List<String>,
    val publishedAt: LocalDate? = null
)

fun main() {
    val article = Article(
        title = "Kotlin highlighting sample",
        tags = listOf("editor", "syntax", "native"),
        publishedAt = LocalDate.now()
    )

    val summary = buildString {
        append(article.title)
        append(" -> ")
        append(article.tags.joinToString(separator = ", "))
    }

    // Test keywords, lambdas, nullable access, and string templates.
    article.publishedAt?.let { date ->
        println("$summary / published=$date")
    } ?: println("Draft: ${article.title}")
}
