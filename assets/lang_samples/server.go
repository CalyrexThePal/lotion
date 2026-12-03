// Tokyo Night Multi-Language Demo — Go
package main

import (
	"encoding/json"
	"log"
	"net/http"
	"time"
)

type Health struct {
	Status    string        `json:"status"`
	Languages int           `json:"languages"`
	Uptime    time.Duration `json:"uptime_ns"`
}

func main() {
	started := time.Now()
	mux := http.NewServeMux()
	mux.HandleFunc("/healthz", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		_ = json.NewEncoder(w).Encode(Health{Status: "ok", Languages: 51, Uptime: time.Since(started)})
	})
	log.Println("lotion telemetry listening on :8080")
	log.Fatal(http.ListenAndServe(":8080", mux))
}
