-- Tokyo Night Multi-Language Demo — SQL
/* Aggregate editor performance telemetry across all 51 supported languages */
WITH recent_sessions AS (
    SELECT
        s.session_id,
        s.language_name,
        s.file_size_bytes,
        s.load_time_ms,
        CASE
            WHEN s.load_time_ms < 2.0 THEN 'ultrafast'
            WHEN s.load_time_ms < 10.0 THEN 'fast'
            ELSE 'normal'
        END AS speed_tier
    FROM editor_telemetry AS s
    INNER JOIN supported_languages AS l
        ON l.id = s.language_id
    WHERE s.created_at >= CURRENT_TIMESTAMP - INTERVAL '7 days'
      AND s.is_benchmark = TRUE
)
SELECT
    language_name,
    speed_tier,
    COUNT(*) AS total_opens,
    ROUND(AVG(load_time_ms), 3) AS avg_load_ms,
    MAX(file_size_bytes) AS largest_file_bytes
FROM recent_sessions
GROUP BY language_name, speed_tier
HAVING COUNT(*) >= 5
ORDER BY avg_load_ms ASC, total_opens DESC
LIMIT 25;
