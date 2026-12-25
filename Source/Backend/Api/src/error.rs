//! API errors: JSON `{ "error": "<code>", "message": "<text>" }` (management-api §3).

use axum::http::StatusCode;
use axum::response::{IntoResponse, Response};
use axum::Json;

#[derive(Debug, thiserror::Error)]
pub enum AppError {
    #[error("{1}")]
    BadRequest(&'static str, String),
    #[error("not signed in")]
    Unauthorized,
    #[error("not found")]
    NotFound,
    #[error("{1}")]
    Conflict(&'static str, String),
    /// Too many failed attempts (guard.rs); try again after the duration.
    #[error("too many attempts; try again in {} minutes", .0.as_secs().div_ceil(60).max(1))]
    TooMany(std::time::Duration),
    /// Every password check is busy (guard.rs).
    #[error("the server is busy; try again in a moment")]
    Busy,
    #[error(transparent)]
    Internal(#[from] anyhow::Error),
}

impl AppError {
    pub fn bad(code: &'static str, message: impl Into<String>) -> Self {
        Self::BadRequest(code, message.into())
    }
    pub fn conflict(code: &'static str, message: impl Into<String>) -> Self {
        Self::Conflict(code, message.into())
    }
}

impl From<sqlx::Error> for AppError {
    fn from(e: sqlx::Error) -> Self {
        Self::Internal(e.into())
    }
}

impl From<axum::extract::rejection::JsonRejection> for AppError {
    fn from(r: axum::extract::rejection::JsonRejection) -> Self {
        Self::BadRequest("invalid_body", r.body_text())
    }
}

/// `Json` for request bodies, with rejections in the API's error shape.
#[derive(axum::extract::FromRequest)]
#[from_request(via(axum::Json), rejection(AppError))]
pub struct ApiJson<T>(pub T);

pub type AppResult<T> = Result<T, AppError>;

impl IntoResponse for AppError {
    fn into_response(self) -> Response {
        let (status, code) = match &self {
            Self::BadRequest(code, _) => (StatusCode::BAD_REQUEST, *code),
            Self::Unauthorized => (StatusCode::UNAUTHORIZED, "unauthorized"),
            Self::NotFound => (StatusCode::NOT_FOUND, "not_found"),
            Self::Conflict(code, _) => (StatusCode::CONFLICT, *code),
            Self::TooMany(_) => (StatusCode::TOO_MANY_REQUESTS, "too_many_attempts"),
            Self::Busy => (StatusCode::SERVICE_UNAVAILABLE, "busy"),
            Self::Internal(e) => {
                // Errors carry SQL and ids, never request bodies, so they are safe to log.
                tracing::error!(error = %e, "internal error");
                (StatusCode::INTERNAL_SERVER_ERROR, "internal")
            }
        };
        let message = match &self {
            Self::Internal(_) => "internal error".to_string(),
            other => other.to_string(),
        };
        let mut res = (status, Json(serde_json::json!({ "error": code, "message": message }))).into_response();
        let retry = match &self {
            Self::TooMany(wait) => Some(wait.as_secs().max(1)),
            Self::Busy => Some(5),
            _ => None,
        };
        if let Some(s) = retry {
            res.headers_mut().insert(axum::http::header::RETRY_AFTER, s.into());
        }
        res
    }
}
