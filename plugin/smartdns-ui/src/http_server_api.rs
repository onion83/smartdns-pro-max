/*************************************************************************
 *
 * Copyright (C) 2018-2025 Ruilin Peng (Nick) <pymumu@gmail.com>.
 *
 * smartdns is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * smartdns is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

use crate::db::*;
use crate::dns_log;
use crate::file_ops;
use crate::http_api_msg::*;
use crate::http_error::*;
use crate::http_jwt::*;
use crate::http_server::*;
use crate::http_server_stream;
use crate::smartdns;
use crate::smartdns::*;
use crate::utils;
use crate::Plugin;

use bytes::Bytes;
use http_body_util::BodyExt;
use http_body_util::Full;
use hyper::{body, Method, Request, Response, StatusCode};
use matchit::Router;
use std::collections::HashMap;
use std::future::Future;
use std::pin::Pin;
use std::sync::Arc;
use url::form_urlencoded;

const PASSWORD_CONFIG_KEY: &str = "smartdns-ui.password";
const REST_API_PATH: &str = "/api";
const GEOSITE_DB_TAG: &str = "geosite.dat*";

type APIRouteFuture<'a, T> = Pin<Box<dyn Future<Output = T> + Send + 'a>>;
type APIRouterFun = fn(
    this: Arc<HttpServer>,
    param: APIRouteParam,
    req: Request<body::Incoming>,
) -> APIRouteFuture<'static, Result<Response<Full<Bytes>>, HttpError>>;
type APIRouteParam = HashMap<String, String>;

pub struct APIRouter {
    pub method: Method,
    pub auth: bool,
    pub handler: APIRouterFun,
}

pub struct API {
    router: Router<std::collections::HashMap<Method, APIRouter>>,
}

macro_rules! APIRoute {
    ( $fn:path) => {
        |r, p, h| Box::pin($fn(r, p, h))
    };
}

#[allow(dead_code)]
impl API {
    #[rustfmt::skip]
    pub fn new() -> Self {
        let mut api = API {
            router: Router::new(),
        };

        api.register(Method::PUT, "/api/service/restart",  true, APIRoute!(API::api_service_restart));
        api.register(Method::PUT, "/api/cache/flush",  true, APIRoute!(API::api_cache_flush));
        api.register(Method::GET, "/api/cache/count",  true, APIRoute!(API::api_cache_count));
        api.register(Method::GET, "/api/cache/domains",  true, APIRoute!(API::api_cache_domains));
        api.register(Method::DELETE, "/api/cache/domains",  true, APIRoute!(API::api_cache_domain_delete));
        api.register(Method::POST, "/api/auth/login",  false, APIRoute!(API::api_auth_login));
        api.register(Method::POST, "/api/auth/logout",  false, APIRoute!(API::api_auth_logout));
        api.register(Method::GET, "/api/auth/check",  true, APIRoute!(API::api_auth_check));
        api.register(Method::PUT, "/api/auth/password",  true, APIRoute!(API::api_auth_change_password));
        api.register(Method::POST, "/api/auth/refresh",  true, APIRoute!(API::api_auth_refresh));
        api.register(Method::GET, "/api/domain",  true, APIRoute!(API::api_domain_get_list));
        api.register(Method::DELETE, "/api/domain",  true, APIRoute!(API::api_domain_delete_list));
        api.register(Method::GET, "/api/domain/count",  true, APIRoute!(API::api_domain_get_list_count));
        api.register(Method::GET, "/api/domain/{id}",  true, APIRoute!(API::api_domain_get_by_id));
        api.register(Method::DELETE, "/api/domain/{id}",  true, APIRoute!(API::api_domain_delete_by_id));
        api.register(Method::GET, "/api/client", true, APIRoute!(API::api_client_get_list));
        api.register(Method::DELETE, "/api/client/{id}",  true, APIRoute!(API::api_client_delete_by_id));
        api.register(Method::GET, "/api/log/stream", true, APIRoute!(API::api_log_stream));
        api.register(Method::PUT, "/api/log/level", true, APIRoute!(API::api_log_set_level));
        api.register(Method::GET, "/api/log/level", true, APIRoute!(API::api_log_get_level));
        api.register(Method::GET, "/api/log/audit/stream", true, APIRoute!(API::api_audit_log_stream));
        api.register(Method::GET, "/api/server/version", false, APIRoute!(API::api_server_version));
        api.register(Method::GET, "/api/upstream-server", true, APIRoute!(API::api_upstream_server_get_list));
        api.register(Method::GET, "/api/config/settings", true, APIRoute!(API::api_config_get_settings));
        api.register(Method::PUT, "/api/config/settings", true, APIRoute!(API::api_config_set_settings));
        api.register(Method::GET, "/api/stats/top/client", true, APIRoute!(API::api_stats_get_top_client));
        api.register(Method::GET, "/api/stats/top/domain", true, APIRoute!(API::api_stats_get_top_domain));
        api.register(Method::GET, "/api/stats/domain-group-query-count", true, APIRoute!(API::api_stats_get_domain_group_query_count));
        api.register(Method::GET, "/api/stats/domain-type-query-count", true, APIRoute!(API::api_stats_get_domain_type_query_count));
        api.register(Method::GET, "/api/stats/prometheus", true, APIRoute!(API::api_stats_get_prometheus));
        api.register(Method::GET, "/api/stats/metrics", true, APIRoute!(API::api_stats_get_metrics));
        api.register(Method::GET, "/api/stats/overview", true, APIRoute!(API::api_stats_get_overview));
        api.register(Method::GET, "/api/stats/hourly-query-count", true, APIRoute!(API::api_stats_get_hourly_query_count));
        api.register(Method::GET, "/api/stats/hourly-query-latency", true, APIRoute!(API::api_stats_get_hourly_query_latency));
        api.register(Method::GET, "/api/stats/hourly-reply-code-stats", true, APIRoute!(API::api_stats_get_hourly_reply_code_stats));
        api.register(Method::GET, "/api/stats/daily-query-count", true, APIRoute!(API::api_stats_get_daily_query_count));
        api.register(Method::PUT, "/api/stats/refresh", true, APIRoute!(API::api_stats_refresh));
        api.register(Method::GET, "/api/database/info", true, APIRoute!(API::api_database_get_info));
        api.register(Method::POST, "/api/database/backup", true, APIRoute!(API::api_database_backup));
        api.register(Method::GET, "/api/database/backups", true, APIRoute!(API::api_database_get_backups));
        api.register(Method::DELETE, "/api/database/backups/{file_name}", true, APIRoute!(API::api_database_delete_backup));
        api.register(Method::POST, "/api/database/cleanup", true, APIRoute!(API::api_database_cleanup));
        api.register(Method::POST, "/api/database/check", true, APIRoute!(API::api_database_check));
        api.register(Method::POST, "/api/database/vacuum", true, APIRoute!(API::api_database_vacuum));
        api.register(Method::POST, "/api/database/recalculate", true, APIRoute!(API::api_database_recalculate));
        api.register(Method::GET, "/api/whois", true, APIRoute!(API::api_whois));
        api.register(Method::GET, "/api/tool/term", true, APIRoute!(API::api_tool_term));
        api.register(Method::GET, "/api/config/file", true, APIRoute!(API::api_config_get_file));
        api.register(Method::PUT, "/api/config/file", true, APIRoute!(API::api_config_put_file));
        api.register(Method::POST, "/api/config/validate", true, APIRoute!(API::api_config_validate));
        api.register(Method::GET, "/api/config/conf-files", true, APIRoute!(API::api_config_conf_files));
        api.register(Method::GET, "/api/config/geosite/list", true, APIRoute!(API::api_config_geosite_list));
        api.register(Method::GET, "/api/config/geosite/file", true, APIRoute!(API::api_config_geosite_get_file));
        api.register(Method::PUT, "/api/config/geosite/file", true, APIRoute!(API::api_config_geosite_put_file));
        api.register(Method::POST, "/api/config/geosite/download", true, APIRoute!(API::api_config_geosite_download));
        api.register(Method::GET, "/api/config/check-domain-rule", true, APIRoute!(API::api_config_check_domain_rule));
        api
    }

    pub fn register(&mut self, method: Method, path: &str, auth: bool, handler: APIRouterFun) {
        let route_data = APIRouter {
            method: method.clone(),
            auth: auth,
            handler: handler,
        };

        let mut m = self.router.at_mut(path);
        if m.is_err() {
            let map_new = std::collections::HashMap::new();
            _ = self.router.insert(path, map_new);
            m = self.router.at_mut(path);
            if m.is_err() {
                return;
            }
        }

        let m = m.unwrap();
        let mutmethod_map = m.value;
        mutmethod_map.insert(method, route_data);
    }

    pub fn get_router(&self, method: &Method, path: &str) -> Option<(&APIRouter, APIRouteParam)> {
        let m = self.router.at(path);
        if m.is_err() {
            return None;
        }

        let m = m.unwrap();
        let method_map = m.value;
        let route_data = method_map.get(method);
        if route_data.is_none() {
            return None;
        }

        let route_data = route_data.unwrap();
        let mut param = APIRouteParam::new();

        m.params.iter().for_each(|(k, v)| {
            let v = v.to_string();
            param.insert(k.to_string(), v);
        });
        Some((route_data, param))
    }

    fn get_params(req: &Request<body::Incoming>) -> HashMap<String, String> {
        let b = req.uri().query().unwrap_or("").to_string();
        form_urlencoded::parse(b.as_ref())
            .into_owned()
            .collect::<HashMap<String, String>>()
    }

    fn params_parser_value<T: std::str::FromStr>(v: Option<&String>) -> Option<T> {
        if v.is_none() {
            return None;
        }
        let v = v.unwrap();

        match T::from_str(&v) {
            Ok(value) => Some(value),
            Err(_) => None,
        }
    }

    fn params_get_value<T: std::str::FromStr>(
        params: &HashMap<String, String>,
        key: &str,
    ) -> Option<T> {
        let v = params.get(key);
        if v.is_none() {
            return None;
        }

        let v = v.unwrap();
        API::params_parser_value(Some(v))
    }

    fn params_get_value_default<T: std::str::FromStr>(
        params: &HashMap<String, String>,
        key: &str,
        default: T,
    ) -> Result<T, HttpError> {
        let v = params.get(key);
        if v.is_none() {
            return Ok(default);
        }
        let v = v.unwrap();
        match v.parse::<T>() {
            Ok(v) => return Ok(v),
            Err(_) => {
                return Err(HttpError::new(
                    StatusCode::BAD_REQUEST,
                    format!("Invalid parameter: {}", key),
                ));
            }
        }
    }

    pub fn response_error(code: StatusCode, msg: &str) -> Result<Response<Full<Bytes>>, HttpError> {
        let bytes = Bytes::from(api_msg_error(msg));
        let mut response = Response::new(Full::new(bytes));
        response
            .headers_mut()
            .insert("Content-Type", "application/json".parse().unwrap());
        *response.status_mut() = code;
        Ok(response)
    }

    pub fn response_build(
        code: StatusCode,
        body: String,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let mut response = Response::new(Full::new(Bytes::from(body)));
        response
            .headers_mut()
            .insert("Content-Type", "application/json".parse().unwrap());
        *response.status_mut() = code;
        Ok(response)
    }

    async fn api_auth_refresh(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let is_https = this.is_https_server();
        let token = HttpServer::get_token_from_header(&req)?;
        let unauth_response =
            || API::response_error(StatusCode::UNAUTHORIZED, "Incorrect username or password.");

        if token.is_none() {
            return unauth_response();
        }

        let token = token.unwrap();
        let conf = this.get_conf();
        let jtw = Jwt::new(
            &conf.username.as_str(),
            conf.password.as_str(),
            "",
            conf.token_expired_time,
        );

        let calim = jtw.decode_token(token.as_str());
        if calim.is_err() {
            return unauth_response();
        }

        let token_new = jtw.refresh_token(token.as_str());
        if token_new.is_err() {
            return unauth_response();
        }

        let token_new = token_new.unwrap();
        let mut resp = API::response_build(
            StatusCode::OK,
            api_msg_auth_token(&token_new.token, &token_new.expire),
        );

        let cookie_token = format!("Bearer {}", token_new.token);
        let token_urlencode = urlencoding::encode(cookie_token.as_str());
        let mut cookie = format!(
            "token={}; HttpOnly; Max-Age={}; Path={}",
            token_urlencode, token_new.expire, REST_API_PATH
        );

        if is_https && conf.enable_cors {
            cookie.push_str("; SameSite=None; Secure");
        }

        resp.as_mut()
            .unwrap()
            .headers_mut()
            .insert(hyper::header::SET_COOKIE, cookie.parse().unwrap());

        resp
    }

    async fn collect_body_limited(
        body: body::Incoming,
        limit: usize,
    ) -> Result<Result<Bytes, Response<Full<Bytes>>>, HttpError> {
        match http_body_util::Limited::new(body, limit).collect().await {
            Ok(body) => Ok(Ok(body.to_bytes())),
            Err(e) if e.is::<http_body_util::LengthLimitError>() => Ok(Err(API::response_error(
                StatusCode::PAYLOAD_TOO_LARGE,
                "Request body exceeds size limit.",
            )?)),
            Err(_) => Ok(Err(API::response_error(
                StatusCode::BAD_REQUEST,
                "Failed to read request body.",
            )?)),
        }
    }

    /// Login
    /// API: POST /api/auth/login
    ///     body:
    /// {
    ///   "username": "admin"
    ///   "password": "password"
    /// }
    async fn api_auth_login(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let is_https = this.is_https_server();
        let body_bytes = match API::collect_body_limited(req.into_body(), 64 * 1024).await? {
            Ok(bytes) => bytes,
            Err(resp) => return Ok(resp),
        };
        let whole_body = String::from_utf8(body_bytes.into())?;
        let userinfo = api_msg_parse_auth(whole_body.as_str());
        if let Err(e) = userinfo {
            return API::response_error(StatusCode::BAD_REQUEST, e.to_string().as_str());
        }

        let conf = this.get_conf();
        let userinfo = userinfo.unwrap();

        if !this.login_attempts_check() {
            return API::response_error(
                StatusCode::FORBIDDEN,
                "Too many login attempts, please try again later.",
            );
        }

        if userinfo.username != conf.username
            || utils::verify_password(userinfo.password.as_str(), conf.password.as_str()) != true
        {
            return API::response_error(
                StatusCode::UNAUTHORIZED,
                "Incorrect username or password.",
            );
        }

        this.login_attempts_reset();

        let jtw = Jwt::new(
            userinfo.username.as_str(),
            conf.password.as_str(),
            "",
            conf.token_expired_time,
        );
        let token = jtw.encode_token();
        let mut resp = API::response_build(
            StatusCode::OK,
            api_msg_auth_token(&token.token, &token.expire),
        );

        let cookie_token = format!("Bearer {}", token.token);
        let token_urlencode = urlencoding::encode(cookie_token.as_str());
        let mut cookie = format!(
            "token={}; HttpOnly; Max-Age={}; Path={}",
            token_urlencode, token.expire, REST_API_PATH
        );

        if is_https && conf.enable_cors {
            cookie.push_str("; SameSite=None; Secure");
        }

        resp.as_mut()
            .unwrap()
            .headers_mut()
            .insert(hyper::header::SET_COOKIE, cookie.parse().unwrap());

        resp
    }

    /// API: GET /api/cache/domains
    async fn api_cache_domains(
        _this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let domains = smartdns::get_cached_domains();
        let json = serde_json::json!({ "domains": domains }).to_string();
        API::response_build(StatusCode::OK, json)
    }

    /// API: DELETE /api/cache/domains?domain=...&qtype=...
    ///   or DELETE /api/cache/domains with {"items":[{"domain":"...","qtype":1}]}
    async fn api_cache_domain_delete(
        _this: Arc<HttpServer>,
        _param: APIRouteParam,
        req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let params = API::get_params(&req);
        let body_bytes = match API::collect_body_limited(req.into_body(), 1024 * 1024).await? {
            Ok(bytes) => bytes,
            Err(resp) => return Ok(resp),
        };

        let removed = if !body_bytes.is_empty() {
            let value: serde_json::Value = match serde_json::from_slice(&body_bytes) {
                Ok(v) => v,
                Err(_) => return API::response_error(StatusCode::BAD_REQUEST, "Invalid parameter."),
            };
            let entries = match value.get("items").and_then(|v| v.as_array()) {
                Some(v) if !v.is_empty() => v,
                _ => return API::response_error(StatusCode::BAD_REQUEST, "Invalid parameter."),
            };
            let mut items: Vec<(String, u16)> = Vec::new();
            for entry in entries {
                let domain = match entry.get("domain").and_then(|v| v.as_str()) {
                    Some(v) if !v.is_empty() => v.to_string(),
                    _ => return API::response_error(StatusCode::BAD_REQUEST, "Invalid parameter."),
                };
                let qtype = match entry.get("qtype").and_then(|v| v.as_u64()) {
                    Some(v) if v <= u16::MAX as u64 => v as u16,
                    _ => return API::response_error(StatusCode::BAD_REQUEST, "Invalid parameter."),
                };
                items.push((domain, qtype));
            }
            smartdns::delete_cached_domains(&items)
        } else {
            let domain = match params.get("domain") {
                Some(v) if !v.is_empty() => v.clone(),
                _ => return API::response_error(StatusCode::BAD_REQUEST, "Invalid parameter."),
            };
            let qtype = match API::params_parser_value::<u16>(params.get("qtype")) {
                Some(v) => v,
                None => return API::response_error(StatusCode::BAD_REQUEST, "Invalid parameter."),
            };
            smartdns::delete_cached_domain(&domain, qtype)
        };

        if removed == 0 {
            return API::response_error(StatusCode::NOT_FOUND, "Not found");
        }
        API::response_build(StatusCode::NO_CONTENT, "".to_string())
    }

    async fn api_auth_logout(
        _this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let mut response = Response::new(Full::new(Bytes::from("")));

        let cookie = format!("token=none; HttpOnly; Max-Age=1; Path={}", REST_API_PATH);

        response
            .headers_mut()
            .insert(hyper::header::SET_COOKIE, cookie.parse().unwrap());
        *response.status_mut() = StatusCode::NO_CONTENT;
        Ok(response)
    }

    async fn api_auth_check(
        _this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        API::response_build(StatusCode::OK, "".to_string())
    }

    async fn api_auth_change_password(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let unauth_response =
            || API::response_error(StatusCode::UNAUTHORIZED, "Incorrect username or password.");
        let token = HttpServer::get_token_from_header(&req)?;
        if token.is_none() {
            return unauth_response();
        }
        let body_bytes = match API::collect_body_limited(req.into_body(), 64 * 1024).await? {
            Ok(bytes) => bytes,
            Err(resp) => return Ok(resp),
        };
        let whole_body = String::from_utf8(body_bytes.into())?;

        let password_info = match api_msg_parse_auth_password_change(whole_body.as_str()) {
            Ok(v) => v,
            Err(e) => {
                return API::response_error(StatusCode::BAD_REQUEST, e.to_string().as_str());
            }
        };

        if !this.login_attempts_check() {
            return API::response_error(
                StatusCode::FORBIDDEN,
                "Too many login attempts, please try again later.",
            );
        }

        let mut conf = this.get_conf_mut();
        if utils::verify_password(password_info.0.as_str(), conf.password.as_str()) != true {
            return API::response_error(StatusCode::FORBIDDEN, "Incorrect password.");
        }

        let hashed_password = match utils::hash_password(password_info.1.as_str(), Some(10000)) {
            Ok(v) => v,
            Err(e) => {
                return API::response_error(
                    StatusCode::INTERNAL_SERVER_ERROR,
                    e.to_string().as_str(),
                );
            }
        };

        let data_server = this.get_data_server();
        conf.password = hashed_password.clone();
        let ret = data_server.set_config(PASSWORD_CONFIG_KEY, hashed_password.as_str());
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        this.login_attempts_reset();
        API::response_build(StatusCode::NO_CONTENT, "".to_string())
    }

    /// Restart the service <br>
    /// API: PUT /api/service/restart
    ///
    async fn api_service_restart(
        _this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let mut response = Response::new(Full::new(Bytes::from("")));
        response
            .headers_mut()
            .insert("Content-Type", "application/json".parse().unwrap());
        *response.status_mut() = StatusCode::NO_CONTENT;
        Plugin::smartdns_restart();
        Ok(response)
    }

    /// Get the number of cache <br>
    /// API: GET /api/cache/count
    ///
    async fn api_cache_count(
        _this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        API::response_build(
            StatusCode::OK,
            api_msg_gen_cache_number(Plugin::dns_cache_total_num()),
        )
    }

    /// Flush the cache <br>
    /// API: PUT /api/cache/flush
    ///
    async fn api_cache_flush(
        _this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        Plugin::dns_cache_flush();
        API::response_build(
            StatusCode::OK,
            api_msg_gen_cache_number(Plugin::dns_cache_total_num()),
        )
    }

    /// Get the number of domain list <br>
    /// API: GET /api/domain/count
    ///
    async fn api_domain_get_list_count(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let count = data_server.get_domain_list_count();
        let body = api_msg_gen_count(count as i64);

        API::response_build(StatusCode::OK, body)
    }

    /// Get the domain by id <br>
    /// API: GET /api/domain/{id}
    async fn api_domain_get_by_id(
        this: Arc<HttpServer>,
        param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let id = API::params_parser_value(param.get("id"));
        if id.is_none() {
            return API::response_error(StatusCode::BAD_REQUEST, "Invalid parameter.");
        }

        let id = id.unwrap();
        let mut get_param = DomainListGetParam::new();
        get_param.id = Some(id);

        let data_server = this.get_data_server();
        let domain_list = data_server.get_domain_list(&get_param)?;
        if domain_list.domain_list.len() == 0 {
            return API::response_error(StatusCode::NOT_FOUND, "Not found");
        }
        let body = api_msg_gen_domain(&domain_list.domain_list[0]);

        API::response_build(StatusCode::OK, body)
    }

    /// Delete the client by id <br>
    /// API: DELETE /api/client/{id}
    ///  parameter: <br>
    async fn api_client_delete_by_id(
        this: Arc<HttpServer>,
        param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let id = match API::params_parser_value(param.get("id")) {
            Some(v) => v,
            None => return API::response_error(StatusCode::BAD_REQUEST, "Invalid parameter."),
        };

        let data_server = this.get_data_server();
        let ret = match data_server.delete_client_by_id(id) {
            Ok(v) => v,
            Err(e) => {
                return API::response_error(
                    StatusCode::INTERNAL_SERVER_ERROR,
                    e.to_string().as_str(),
                )
            }
        };

        if ret == 0 {
            return API::response_error(StatusCode::NOT_FOUND, "Not found");
        }

        API::response_build(StatusCode::NO_CONTENT, "".to_string())
    }

    /// Delete the domain by id <br>
    /// API: DELETE /api/domain/{id}
    ///
    async fn api_domain_delete_by_id(
        this: Arc<HttpServer>,
        param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let id = match API::params_parser_value(param.get("id")) {
            Some(v) => v,
            None => return API::response_error(StatusCode::BAD_REQUEST, "Invalid parameter."),
        };

        let data_server = this.get_data_server();
        let ret = match data_server.delete_domain_by_id(id) {
            Ok(v) => v,
            Err(e) => {
                return API::response_error(
                    StatusCode::INTERNAL_SERVER_ERROR,
                    e.to_string().as_str(),
                )
            }
        };

        if ret == 0 {
            return API::response_error(StatusCode::NOT_FOUND, "Not found");
        }

        API::response_build(StatusCode::NO_CONTENT, "".to_string())
    }

    /// Get the domain list <br>
    /// API: GET /api/domain <br>
    ///   parameter: <br>
    ///     page_num: u32: Page number <br>
    ///     page_size: u32: Page size <br>
    ///     domain: String: Domain <br>
    ///     domain_type: String: Domain type <br>
    ///     domain_type_filter_mode: String: Domain type filter mode, equals or notEqual <br>
    ///     domain_group: String: Domain group <br>
    ///     domain_group_filter_mode: String: Domain group filter mode, equals or notEqual <br>
    ///     client: String: Client <br>
    ///     reply_code: String: Reply code <br>
    ///
    ///
    async fn api_domain_get_list(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let params = API::get_params(&req);

        let page_num = API::params_get_value_default(&params, "page_num", 1 as u64)?;
        let page_size = API::params_get_value_default(&params, "page_size", 10 as u64)?;
        if page_num == 0 || page_size == 0 {
            return API::response_error(
                StatusCode::BAD_REQUEST,
                "Invalid parameter: page_num or page_size",
            );
        }

        let id = API::params_get_value(&params, "id");
        let domain = API::params_get_value(&params, "domain");
        let domain_filter_mode = API::params_get_value(&params, "domain_filter_mode");
        let domain_type = API::params_get_value(&params, "domain_type");
        let domain_type_filter_mode = API::params_get_value(&params, "domain_type_filter_mode");
        let domain_group = API::params_get_value(&params, "domain_group");
        let domain_group_filter_mode = API::params_get_value(&params, "domain_group_filter_mode");
        let client = API::params_get_value(&params, "client");
        let reply_code = API::params_get_value(&params, "reply_code");
        let order = API::params_get_value(&params, "order");
        let is_blocked = API::params_get_value(&params, "is_blocked");
        let timestamp_after = API::params_get_value(&params, "timestamp_after");
        let timestamp_before = API::params_get_value(&params, "timestamp_before");
        let cursor = API::params_get_value(&params, "cursor");
        let cursor_direction =
            match API::params_get_value_default(&params, "cursor_direction", "next".to_string()) {
                Ok(v) => v,
                Err(e) => {
                    return Ok(e.to_response());
                }
            };
        let total_count = API::params_get_value(&params, "total_count");

        let mut param = DomainListGetParam::new();
        param.id = id;
        param.page_num = page_num;
        param.page_size = page_size;
        param.domain = domain;
        param.domain_filter_mode = domain_filter_mode;
        param.domain_type = domain_type;
        param.domain_type_filter_mode = domain_type_filter_mode;
        param.domain_group = domain_group;
        param.domain_group_filter_mode = domain_group_filter_mode;
        param.client = client;
        param.reply_code = reply_code;
        param.order = order;
        param.is_blocked = is_blocked;
        param.timestamp_after = timestamp_after;
        param.timestamp_before = timestamp_before;

        if cursor.is_some() || total_count.is_some() {
            let param_cursor = DomainListGetParamCursor {
                id: if cursor.is_some() { cursor } else { None },
                total_count: if total_count.is_some() {
                    total_count.unwrap()
                } else {
                    0
                },
                direction: cursor_direction,
            };
            param.cursor = Some(param_cursor);
        }

        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || {
            let ret = data_server
                .get_domain_list(&param)
                .map_err(|e| e.to_string());
            if let Err(e) = ret {
                return Err(e.to_string());
            }

            let ret = ret.unwrap();

            return Ok(ret);
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let domain_list = ret.unwrap();
        let list_count = domain_list.total_count;
        let mut total_page = list_count / page_size;
        if list_count % page_size != 0 {
            total_page += 1;
        }

        let total_count = domain_list.total_count;
        let body = api_msg_gen_domain_list(&domain_list, total_page, total_count);

        API::response_build(StatusCode::OK, body)
    }

    /// Delete the domain list before timestamp <br>
    /// API: DELETE /api/domain <br>
    ///   parameter: <br>
    ///     timestamp: u64: Unix timestamp <br>
    ///
    async fn api_domain_delete_list(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let params = API::get_params(&req);
        let timestamp_before = API::params_get_value(&params, "timestamp_before");
        if timestamp_before.is_none() {
            return API::response_error(StatusCode::BAD_REQUEST, "Invalid parameter.");
        }

        let timestamp_before = timestamp_before.unwrap();
        let data_server = this.get_data_server();
        let ret = data_server.delete_domain_before_timestamp(timestamp_before);
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        if *ret.as_ref().unwrap() == 0 {
            return API::response_error(StatusCode::NOT_FOUND, "Not found");
        }

        let body = api_msg_gen_count(ret.unwrap() as i64);
        API::response_build(StatusCode::OK, body)
    }

    async fn api_client_get_list(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let params = API::get_params(&req);

        let page_num = API::params_get_value_default(&params, "page_num", 1 as u64)?;
        let page_size = API::params_get_value_default(&params, "page_size", 10 as u64)?;
        if page_num == 0 || page_size == 0 {
            return API::response_error(
                StatusCode::BAD_REQUEST,
                "Invalid parameter: page_num or page_size",
            );
        }

        let id = API::params_get_value(&params, "id");
        let client_ip = API::params_get_value(&params, "client_ip");
        let hostname = API::params_get_value(&params, "hostname");
        let mac = API::params_get_value(&params, "mac");
        let timestamp_after = API::params_get_value(&params, "timestamp_after");
        let timestamp_before = API::params_get_value(&params, "timestamp_before");
        let order = API::params_get_value(&params, "order");
        let cursor = API::params_get_value(&params, "cursor");
        let cursor_direction =
            match API::params_get_value_default(&params, "cursor_direction", "next".to_string()) {
                Ok(v) => v,
                Err(e) => {
                    return Ok(e.to_response());
                }
            };
        let total_count = API::params_get_value(&params, "total_count");

        let mut param = ClientListGetParam::new();
        param.id = id;
        param.page_num = page_num;
        param.page_size = page_size;
        param.client_ip = client_ip;
        param.hostname = hostname;
        param.mac = mac;
        param.order = order;
        param.timestamp_after = timestamp_after;
        param.timestamp_before = timestamp_before;

        if cursor.is_some() || total_count.is_some() {
            let param_cursor = ClientListGetParamCursor {
                id: if cursor.is_some() { cursor } else { None },
                total_count: if total_count.is_some() {
                    total_count.unwrap()
                } else {
                    0
                },
                direction: cursor_direction,
            };
            param.cursor = Some(param_cursor);
        }

        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || {
            let ret = data_server
                .get_client_list(&param)
                .map_err(|e| e.to_string());
            if let Err(e) = ret {
                return Err(e.to_string());
            }

            let ret = ret.unwrap();

            return Ok(ret);
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let client_list = ret.unwrap();
        let list_count = client_list.total_count;
        let mut total_page = list_count / page_size;
        if list_count % page_size != 0 {
            total_page += 1;
        }

        let total_count = client_list.total_count;
        let body = api_msg_gen_client_list(&client_list, total_page, total_count);

        API::response_build(StatusCode::OK, body)
    }

    async fn api_log_stream(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        mut req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        if hyper_tungstenite::is_upgrade_request(&req) {
            let (response, websocket) = hyper_tungstenite::upgrade(&mut req, None)
                .map_err(|e| HttpError::new(StatusCode::INTERNAL_SERVER_ERROR, e.to_string()))?;

            tokio::spawn(async move {
                if let Err(e) = http_server_stream::serve_log_stream(this, websocket).await {
                    dns_log!(LogLevel::DEBUG, "Error in websocket connection: {e}");
                }
            });

            Ok(response)
        } else {
            return API::response_error(StatusCode::BAD_REQUEST, "Need websocket upgrade.");
        }
    }

    async fn api_audit_log_stream(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        mut req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        if hyper_tungstenite::is_upgrade_request(&req) {
            let (response, websocket) = hyper_tungstenite::upgrade(&mut req, None)
                .map_err(|e| HttpError::new(StatusCode::INTERNAL_SERVER_ERROR, e.to_string()))?;

            tokio::spawn(async move {
                if let Err(e) = http_server_stream::serve_audit_log_stream(this, websocket).await {
                    dns_log!(LogLevel::DEBUG, "Error in websocket connection: {e}");
                }
            });

            Ok(response)
        } else {
            return API::response_error(StatusCode::BAD_REQUEST, "Need websocket upgrade.");
        }
    }

    async fn api_log_set_level(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let body_bytes = match API::collect_body_limited(_req.into_body(), 64 * 1024).await? {
            Ok(bytes) => bytes,
            Err(resp) => return Ok(resp),
        };
        let whole_body = String::from_utf8(body_bytes.into())?;
        let level = api_msg_parse_loglevel(whole_body.as_str());
        if let Err(e) = level {
            return API::response_error(StatusCode::BAD_REQUEST, e.to_string().as_str());
        }

        let level = level.unwrap();
        dns_log_set_level(level);
        let data_server = this.get_data_server();
        _ = data_server.set_config("log-level", level.to_string().as_str());
        API::response_build(StatusCode::NO_CONTENT, "".to_string())
    }

    async fn api_log_get_level(
        _this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let level = dns_log_get_level();
        let msg = api_msg_gen_loglevel(level);
        API::response_build(StatusCode::OK, msg)
    }

    async fn api_server_version(
        _this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let server_version = &smartdns::smartdns_version();
        let ui_version = &smartdns::smartdns_ui_version();
        let msg = api_msg_gen_version(server_version, ui_version);
        API::response_build(StatusCode::OK, msg)
    }

    async fn api_upstream_server_get_list(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let upstream_server_list = data_server.get_upstream_server_list()?;
        let body = api_msg_gen_upstream_server_list(&upstream_server_list);

        API::response_build(StatusCode::OK, body)
    }

    async fn api_config_get_settings(
        this: Arc<HttpServer>,
        param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let key = API::params_get_value(&param, "key");

        let data_server = this.get_data_server();
        let settings = data_server.get_config_list();
        if settings.is_err() {
            return API::response_error(StatusCode::NOT_FOUND, "Not found");
        }

        let mut settings = settings.unwrap();
        this.get_conf().settings_map().iter().for_each(|(k, v)| {
            if settings.get(k).is_none() {
                settings.insert(k.to_string(), v.to_string());
            }
        });
        let pass = settings.get(PASSWORD_CONFIG_KEY);
        if pass.is_some() {
            let pass = "********".to_string();
            settings.insert(PASSWORD_CONFIG_KEY.to_string(), pass);
        }

        if key.is_some() {
            let key: String = key.unwrap();
            let value = settings.get(key.as_str());
            if value.is_none() {
                return API::response_error(StatusCode::NOT_FOUND, "Not found");
            }

            let mut map = std::collections::HashMap::new();
            map.insert(key, value.unwrap().clone());
            let msg = api_msg_gen_key_value(&map);
            return API::response_build(StatusCode::OK, msg);
        }

        let msg = api_msg_gen_key_value(&settings);
        API::response_build(StatusCode::OK, msg)
    }

    async fn api_config_set_settings(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let body_bytes = match API::collect_body_limited(req.into_body(), 64 * 1024).await? {
            Ok(bytes) => bytes,
            Err(resp) => return Ok(resp),
        };
        let whole_body = String::from_utf8(body_bytes.into())?;
        let settings = api_msg_parse_key_value(whole_body.as_str());
        if let Err(e) = settings {
            return API::response_error(StatusCode::BAD_REQUEST, e.to_string().as_str());
        }

        let settings = settings.unwrap();
        for (key, value) in settings {
            if key == PASSWORD_CONFIG_KEY {
                continue;
            }
            let ret = data_server.set_config(key.as_str(), value.as_str());
            if let Err(e) = ret {
                return API::response_error(
                    StatusCode::INTERNAL_SERVER_ERROR,
                    e.to_string().as_str(),
                );
            }
        }

        API::response_build(StatusCode::NO_CONTENT, "".to_string())
    }

    async fn api_stats_get_top_client(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let params = API::get_params(&_req);
        let count = API::params_get_value(&params, "count");

        let ret = API::call_blocking(this, move || {
            let ret = data_server.get_top_client_top_list(count);
            if let Err(e) = ret {
                return Err(e.to_string());
            }

            let ret = ret.unwrap();

            return Ok(ret);
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_top_client_list(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    async fn api_stats_get_top_domain(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let params = API::get_params(&_req);
        let count = API::params_get_value(&params, "count");

        let ret = API::call_blocking(this, move || {
            let ret = data_server.get_top_domain_top_list(count);
            if let Err(e) = ret {
                return Err(e.to_string());
            }

            let ret = ret.unwrap();

            return Ok(ret);
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_top_domain_list(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    async fn api_stats_get_domain_group_query_count(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || {
            let ret = data_server.get_domain_group_query_count();
            if let Err(e) = ret {
                return Err(e.to_string());
            }

            Ok(ret.unwrap())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_domain_group_query_count(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    async fn api_stats_get_domain_type_query_count(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || {
            let ret = data_server.get_domain_type_query_count();
            if let Err(e) = ret {
                return Err(e.to_string());
            }

            Ok(ret.unwrap())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_domain_type_query_count(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    async fn api_stats_get_prometheus(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let metrics = this.get_data_server().get_metrics()?;
        let body = api_msg_gen_prometheus_metrics(&metrics);
        let mut response = Response::new(Full::new(Bytes::from(body)));
        response.headers_mut().insert(
            hyper::header::CONTENT_TYPE,
            hyper::header::HeaderValue::from_static("text/plain; version=0.0.4; charset=utf-8"),
        );
        Ok(response)
    }

    async fn api_stats_get_metrics(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        mut req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        if hyper_tungstenite::is_upgrade_request(&req) {
            let (response, websocket) = hyper_tungstenite::upgrade(&mut req, None)
                .map_err(|e| HttpError::new(StatusCode::INTERNAL_SERVER_ERROR, e.to_string()))?;

            tokio::spawn(async move {
                if let Err(e) = http_server_stream::serve_metrics(data_server, websocket).await {
                    dns_log!(LogLevel::DEBUG, "Error in websocket connection: {e}");
                }
            });

            Ok(response)
        } else {
            let metrics = data_server.get_metrics()?;
            let body = api_msg_gen_metrics_data(&metrics);
            return API::response_build(StatusCode::OK, body);
        }
    }

    async fn api_stats_get_overview(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let overview = data_server.get_overview()?;
        let body = api_msg_gen_stats_overview(&overview);
        return API::response_build(StatusCode::OK, body);
    }

    async fn api_stats_refresh(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || -> Result<(), String> {
            data_server.get_stat().refresh();
            Ok(())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        API::response_build(StatusCode::NO_CONTENT, "".to_string())
    }

    async fn api_database_get_info(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || {
            data_server
                .get_database_info()
                .map_err(|e| e.to_string())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_database_info(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    async fn api_database_backup(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || {
            data_server
                .backup_database()
                .map_err(|e| e.to_string())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_database_backup_result(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    /// Get all backup files in the database directory <br>
    /// API: GET /api/database/backups
    async fn api_database_get_backups(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || {
            data_server
                .list_database_backups()
                .map_err(|e| e.to_string())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_database_backup_list(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    /// Delete a database backup file <br>
    /// API: DELETE /api/database/backups/{file_name}
    async fn api_database_delete_backup(
        this: Arc<HttpServer>,
        param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let file_name = match param.get("file_name") {
            Some(v) => v.clone(),
            None => return API::response_error(StatusCode::BAD_REQUEST, "Invalid parameter."),
        };
        if !is_database_backup_file_name(&file_name) {
            return API::response_error(StatusCode::BAD_REQUEST, "Invalid backup file name");
        }

        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || {
            data_server
                .delete_database_backup(&file_name)
                .map_err(|e| e.to_string())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        match ret {
            Ok(true) => API::response_build(StatusCode::NO_CONTENT, "".to_string()),
            Ok(false) => API::response_error(StatusCode::NOT_FOUND, "Backup file not found"),
            Err(e) => {
                if e == "Invalid backup file" {
                    API::response_error(StatusCode::BAD_REQUEST, e.as_str())
                } else {
                    API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.as_str())
                }
            }
        }
    }

    async fn api_database_cleanup(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let body_bytes = match API::collect_body_limited(req.into_body(), 64 * 1024).await? {
            Ok(bytes) => bytes,
            Err(resp) => return Ok(resp),
        };
        let whole_body = String::from_utf8(body_bytes.into())?;
        let retention_days = api_msg_parse_database_cleanup_request(whole_body.as_str());
        if let Err(e) = retention_days {
            return API::response_error(StatusCode::BAD_REQUEST, e.to_string().as_str());
        }
        let retention_days = retention_days.unwrap();

        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || {
            data_server
                .cleanup_database(retention_days)
                .map_err(|e| e.to_string())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_database_cleanup_result(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    async fn api_database_check(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || {
            data_server
                .check_database()
                .map_err(|e| e.to_string())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_database_check_result(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    async fn api_database_vacuum(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || {
            data_server
                .vacuum_database()
                .map_err(|e| e.to_string())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_database_vacuum_result(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    async fn api_database_recalculate(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || {
            data_server
                .recalculate_database_statistics()
                .map_err(|e| e.to_string())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_database_recalculate_result(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    async fn api_stats_get_daily_query_count(
        this: Arc<HttpServer>,
        param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let past_days = API::params_get_value(&param, "past_days");
        let ret = API::call_blocking(this, move || {
            let ret = data_server.get_daily_query_count(past_days);
            if let Err(e) = ret {
                return Err(e.to_string());
            }

            let ret = ret.unwrap();

            return Ok(ret);
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_daily_query_count(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    async fn api_stats_get_hourly_query_count(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let params = API::get_params(&_req);
        let past_hours = API::params_get_value(&params, "past_hours");
        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || {
            let ret = data_server.get_hourly_query_count(past_hours);
            if let Err(e) = ret {
                return Err(e.to_string());
            }

            let ret = ret.unwrap();

            return Ok(ret);
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_hourly_query_count(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    async fn api_stats_get_hourly_query_latency(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || {
            let ret = data_server.get_hourly_query_latency();
            if let Err(e) = ret {
                return Err(e.to_string());
            }
            Ok(ret.unwrap())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_hourly_query_latency(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    async fn api_stats_get_hourly_reply_code_stats(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let data_server = this.get_data_server();
        let ret = API::call_blocking(this, move || {
            let ret = data_server.get_hourly_reply_code_stats();
            if let Err(e) = ret {
                return Err(e.to_string());
            }
            Ok(ret.unwrap())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_hourly_reply_code_stats(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    async fn api_whois(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let params = API::get_params(&_req);
        let domain = API::params_get_value(&params, "domain");
        if domain.is_none() {
            return API::response_error(StatusCode::BAD_REQUEST, "Invalid parameter.");
        }

        let domain: String = domain.unwrap();
        let data_server = this.get_data_server();
        let ret = data_server.whois(domain.as_str()).await;

        if let Err(e) = ret {
            return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
        }

        let body = api_msg_gen_whois_info(&ret.unwrap());
        API::response_build(StatusCode::OK, body)
    }

    async fn api_tool_term(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        mut req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        if this.get_conf().enable_terminal != true {
            return API::response_error(StatusCode::FORBIDDEN, "Terminal is disabled.");
        }

        if hyper_tungstenite::is_upgrade_request(&req) {
            let (response, websocket) = hyper_tungstenite::upgrade(&mut req, None)
                .map_err(|e| HttpError::new(StatusCode::INTERNAL_SERVER_ERROR, e.to_string()))?;

            #[cfg(target_os = "linux")]
            tokio::spawn(async move {
                if let Err(e) = http_server_stream::serve_term(websocket).await {
                    dns_log!(LogLevel::DEBUG, "Error in websocket connection: {e}");
                }
            });

            Ok(response)
        } else {
            return API::response_error(StatusCode::BAD_REQUEST, "Need websocket upgrade.");
        }
    }

    /// Read a configuration file <br>
    /// API: GET /api/config/file?path=<filename> <br>
    /// The path must be a filename within the config directory (validated server-side).
    async fn api_config_get_file(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let params = API::get_params(&req);
        let path = API::params_get_value(&params, "path");
        if path.is_none() {
            return API::response_error(StatusCode::BAD_REQUEST, "Missing parameter: path");
        }

        let path: String = path.unwrap();

        let ret = API::call_blocking(this, move || {
            let result = file_ops::read_config_file(&path);
            if let Err(e) = result {
                return Err(e.to_string());
            }
            Ok(result.unwrap())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(
                StatusCode::INTERNAL_SERVER_ERROR,
                e.to_string().as_str(),
            );
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(
                StatusCode::INTERNAL_SERVER_ERROR,
                e.to_string().as_str(),
            );
        }

        let config = ret.unwrap();
        let body = serde_json::json!({
            "path": config.path,
            "content": config.content,
        })
        .to_string();

        API::response_build(StatusCode::OK, body)
    }

    /// Write a configuration file <br>
    /// API: PUT /api/config/file?path=<filename> <br>
    /// Body: { "content": "..." }
    async fn api_config_put_file(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let params = API::get_params(&req);
        let path = API::params_get_value(&params, "path");
        if path.is_none() {
            return API::response_error(StatusCode::BAD_REQUEST, "Missing parameter: path");
        }

        let path: String = path.unwrap();

        let body_bytes = match API::collect_body_limited(req.into_body(), 4 * 1024 * 1024).await? {
            Ok(bytes) => bytes,
            Err(resp) => return Ok(resp),
        };
        let whole_body = String::from_utf8(body_bytes.into())?;
        let v: serde_json::Value = match serde_json::from_str(&whole_body) {
            Ok(v) => v,
            Err(e) => {
                return API::response_error(StatusCode::BAD_REQUEST, e.to_string().as_str());
            }
        };

        let content = v["content"].as_str();
        if content.is_none() {
            return API::response_error(StatusCode::BAD_REQUEST, "Missing field: content");
        }
        let content = content.unwrap();

        let _data_server = this.get_data_server();
        let content = content.to_string();
        let ret = API::call_blocking(this, move || {
            let result = file_ops::write_config_file(&path, &content);
            if let Err(e) = result {
                return Err(e.to_string());
            }
            Ok(())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(
                StatusCode::INTERNAL_SERVER_ERROR,
                e.to_string().as_str(),
            );
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(
                StatusCode::INTERNAL_SERVER_ERROR,
                e.to_string().as_str(),
            );
        }

        API::response_build(StatusCode::OK, "{}".to_string())
    }

    /// Validate configuration files <br>
    /// API: POST /api/config/validate <br>
    /// Runs `smartdns -t -c <main_config>` as a subprocess.
    /// Always validates the main config, which recursively includes all sub-configs via conf-file.
    async fn api_config_validate(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let conf_file = match file_ops::read_main_config() {
            Ok(c) => c.path,
            Err(e) => {
                return API::response_error(
                    StatusCode::INTERNAL_SERVER_ERROR,
                    e.to_string().as_str(),
                );
            }
        };

        let ret = API::call_blocking(this, move || {
            let result = file_ops::validate_config_file(&conf_file);
            if let Err(e) = result {
                return Err(e.to_string());
            }
            Ok(result.unwrap())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(
                StatusCode::INTERNAL_SERVER_ERROR,
                e.to_string().as_str(),
            );
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(
                StatusCode::INTERNAL_SERVER_ERROR,
                e.to_string().as_str(),
            );
        }

        let result = ret.unwrap();
        let body = serde_json::json!({
            "valid": result.valid,
            "message": result.message,
        })
        .to_string();

        API::response_build(StatusCode::OK, body)
    }

    /// Get the list of config files (main + sub-configs via conf-file) <br>
    /// API: GET /api/config/conf-files
    async fn api_config_conf_files(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let ret = API::call_blocking(this, move || {
            let result = file_ops::parse_conf_files();
            if let Err(e) = result {
                return Err(e.to_string());
            }
            Ok(result.unwrap())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(
                StatusCode::INTERNAL_SERVER_ERROR,
                e.to_string().as_str(),
            );
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(
                StatusCode::INTERNAL_SERVER_ERROR,
                e.to_string().as_str(),
            );
        }

        let files = ret.unwrap();
        let body = serde_json::json!({
            "conf_files": files,
        })
        .to_string();

        API::response_build(StatusCode::OK, body)
    }

    /// Get the list of geosite data files <br>
    /// API: GET /api/config/geosite/list
    async fn api_config_geosite_list(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let ret = API::call_blocking(this, move || {
            let files = file_ops::get_geosite_list().map_err(|e| e.to_string())?;
            let db = match file_ops::get_geosite_db_info() {
                Ok(db) => db,
                Err(e) => {
                    dns_log!(crate::smartdns::LogLevel::ERROR, "[geosite] {}", e);
                    None
                }
            };
            Ok::<_, String>((files, db))
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(
                StatusCode::INTERNAL_SERVER_ERROR,
                e.to_string().as_str(),
            );
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(
                StatusCode::INTERNAL_SERVER_ERROR,
                e.to_string().as_str(),
            );
        }

        let (files, geosite_db) = ret.unwrap();
        let body = serde_json::json!({
            "geosite_files": files,
            "geosite_db": geosite_db,
        })
        .to_string();

        API::response_build(StatusCode::OK, body)
    }

    /// Read a geosite file content <br>
    /// API: GET /api/config/geosite/file?tag=<tag>
    /// The tag identifies the geosite-dat entry; the backend resolves the path internally.
    async fn api_config_geosite_get_file(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let params = API::get_params(&req);
        let tag = API::params_get_value(&params, "tag");
        if tag.is_none() {
            return API::response_error(StatusCode::BAD_REQUEST, "Missing parameter: tag");
        }

        let tag: String = tag.unwrap();

        let tag_for_response = tag.clone();

        // Resolve tag -> (resolved_path, source, cache_path) via get_geosite_list
        let ret = API::call_blocking(this, move || {
            let files = file_ops::get_geosite_list().map_err(|e| e.to_string())?;
            let file = files.into_iter().find(|f| f.name == tag)
                .ok_or_else(|| format!("Geosite file '{}' not found in config", tag))?;

            let file_to_read = if file.source == "remote" {
                file.cache_path.as_ref()
                    .ok_or_else(|| format!("Remote geosite '{}' has no cache_path (file not yet downloaded)", file.name))?
                    .clone()
            } else {
                file.path.clone()
            };

            let content = file_ops::read_geosite_file(&file_to_read).map_err(|e| e.to_string())?;
            let file_info = file_ops::get_geosite_file_metadata(&file_to_read).ok();
            Ok::<_, String>((content, file_info, file))
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(
                StatusCode::INTERNAL_SERVER_ERROR,
                e.to_string().as_str(),
            );
        }

        let inner = ret.unwrap();
        if let Err(e) = inner {
            return API::response_error(
                StatusCode::NOT_FOUND,
                e.to_string().as_str(),
            );
        }

        let (content, file_info, file_info_entry) = inner.unwrap();

        let body = serde_json::json!({
            "tag": tag_for_response,
            "path": file_info_entry.path,
            "content": content,
            "file_info": file_info,
        })
        .to_string();

        API::response_build(StatusCode::OK, body)
    }

    /// Write a geosite file content <br>
    /// API: PUT /api/config/geosite/file?tag=<tag> <br>
    /// The tag identifies the geosite-dat entry; the backend resolves the path internally.
    /// Body: { "content": "..." }
    async fn api_config_geosite_put_file(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let params = API::get_params(&req);
        let tag = API::params_get_value(&params, "tag");
        if tag.is_none() {
            return API::response_error(StatusCode::BAD_REQUEST, "Missing parameter: tag");
        }

        let tag: String = tag.unwrap();

        let bytes = match API::collect_body_limited(req.into_body(), 64 * 1024 * 1024 + 65536).await? {
            Ok(bytes) => bytes,
            Err(resp) => return Ok(resp),
        };
        let whole_body = String::from_utf8(bytes.into())?;
        let v: serde_json::Value = match serde_json::from_str(&whole_body) {
            Ok(v) => v,
            Err(e) => {
                return API::response_error(StatusCode::BAD_REQUEST, e.to_string().as_str());
            }
        };

        let content = v["content"].as_str();
        if content.is_none() {
            return API::response_error(StatusCode::BAD_REQUEST, "Missing field: content");
        }
        let content = content.unwrap().to_string();
        let allow_empty = match v.get("allow_empty") {
            None => true,
            Some(serde_json::Value::Bool(value)) => *value,
            Some(_) => return API::response_error(StatusCode::BAD_REQUEST, "allow_empty must be a boolean."),
        };

        let ret = API::call_blocking(this, move || {
            // Resolve tag -> file path via get_geosite_list
            let files = file_ops::get_geosite_list().map_err(|e| e.to_string())?;
            let file = files.into_iter().find(|f| f.name == tag)
                .ok_or_else(|| format!("Geosite file '{}' not found in config", tag))?;

            let file_to_write = if file.source == "remote" {
                file.cache_path.as_ref()
                    .ok_or_else(|| format!("Remote geosite '{}' has no cache_path", file.name))?
                    .clone()
            } else {
                file.path.clone()
            };

            let result = file_ops::write_geosite_file(&tag, &file_to_write, &content, allow_empty);
            if let Err(e) = result {
                return Err(e.to_string());
            }

            Ok(())
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(
                StatusCode::INTERNAL_SERVER_ERROR,
                e.to_string().as_str(),
            );
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            let msg = e.to_string();
            let status = if msg.starts_with("[geosite-save:invalid_content]")
                || msg.starts_with("[geosite-save:empty_replacement]")
                || msg.starts_with("[geosite-save:path]")
                || msg.starts_with("[geosite-save:size]")
                || msg.starts_with("[geosite-save:not_found]")
            {
                StatusCode::BAD_REQUEST
            } else {
                StatusCode::INTERNAL_SERVER_ERROR
            };
            return API::response_error(status, msg.as_str());
        }

        API::response_build(StatusCode::OK, "{}".to_string())
    }

    /// Trigger download of remote geosite-dat files <br>
    /// API: POST /api/config/geosite/download[?tag=<name>] <br>
    /// Without tag: downloads all URL-based geosite-dat sources and reloads rules. <br>
    /// With tag: downloads only the specified remote geosite-dat source. <br>
    /// Synchronously downloads all URL-based geosite-dat sources and reloads rules.
    /// Returns: { "message": "..." }
    async fn api_config_geosite_download(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let params = API::get_params(&req);
        let tag: Option<String> = API::params_get_value(&params, "tag");

        if let Some(tag) = tag {
            if tag == GEOSITE_DB_TAG {
                let ret = API::call_blocking(this, move || smartdns::geosite_db_update_sync(true)).await;
                if let Err(e) = ret {
                    return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.to_string().as_str());
                }
                let updated = match ret.unwrap() {
                    Ok(updated) => updated,
                    Err(e) => return API::response_error(StatusCode::INTERNAL_SERVER_ERROR, e.as_str()),
                };
                let body = serde_json::json!({
                    "message": if updated {
                        "Geosite database updated successfully"
                    } else {
                        "Geosite database is up to date"
                    },
                    "updated": updated,
                })
                .to_string();
                return API::response_build(StatusCode::OK, body);
            }
            // Single-file download: resolve tag -> download only that URL source
            let tag_owned = tag.clone();
            let ret = API::call_blocking(this, move || {
                let files = file_ops::get_geosite_list().map_err(|e| e.to_string())?;
                let file = files.into_iter().find(|f| f.name == tag_owned)
                    .ok_or_else(|| format!("Geosite file '{}' not found in config", tag_owned))?;

                if file.source != "remote" {
                    return Err(format!("Geosite '{}' is a local file, cannot download", tag_owned));
                }

                dns_log!(crate::smartdns::LogLevel::INFO,
                    "[geosite] Downloading single file: tag='{}'", tag_owned);

                let result = smartdns::geosite_download_single_url_file_sync(&tag_owned, true);
                if let Err(e) = result {
                    return Err(e);
                }
                Ok(())
            })
            .await;

            if let Err(e) = ret {
                return API::response_error(
                    StatusCode::INTERNAL_SERVER_ERROR,
                    e.to_string().as_str(),
                );
            }

            let ret = ret.unwrap();
            if let Err(e) = ret {
                return API::response_error(
                    StatusCode::INTERNAL_SERVER_ERROR,
                    e.to_string().as_str(),
                );
            }

            let body = serde_json::json!({
                "message": format!("Geosite '{}' download completed successfully", tag),
            })
            .to_string();

            API::response_build(StatusCode::OK, body)
        } else {
            // Full download: download all URL sources
            let ret = API::call_blocking(this, move || {
                let result = smartdns::geosite_download_url_files_sync_force();
                if let Err(e) = result {
                    return Err(e);
                }
                Ok(())
            })
            .await;

            if let Err(e) = ret {
                return API::response_error(
                    StatusCode::INTERNAL_SERVER_ERROR,
                    e.to_string().as_str(),
                );
            }

            let ret = ret.unwrap();
            if let Err(e) = ret {
                return API::response_error(
                    StatusCode::INTERNAL_SERVER_ERROR,
                    e.to_string().as_str(),
                );
            }

            let body = serde_json::json!({
                "message": "Geosite download completed successfully",
            })
            .to_string();

            API::response_build(StatusCode::OK, body)
        }
    }

    /// Check domain rule resolution chain <br>
    /// API: GET /api/config/check-domain-rule?domain=&lt;domain&gt;&amp;clear_cache=1&amp;query_all_servers=1 <br>
    /// Runs `dns_server_trace_domain()` via FFI: a real query is issued through the running
    /// server pipeline and the rule actions that fired are returned as `trace_events`
    /// (Inspect Pro Max). This is the only resolution path; the `trace` parameter is
    /// accepted for backward compatibility but ignored.
    /// When `clear_cache=1`, cached entries of the domain are removed first and a fresh
    /// upstream query is made.
    /// When `query_all_servers=1`, all servers (including fallback) are queried and the
    /// result is not written to the cache.
    async fn api_config_check_domain_rule(
        this: Arc<HttpServer>,
        _param: APIRouteParam,
        _req: Request<body::Incoming>,
    ) -> Result<Response<Full<Bytes>>, HttpError> {
        let params = API::get_params(&_req);
        let domain = API::params_get_value::<String>(&params, "domain");
        if domain.is_none() {
            return API::response_error(StatusCode::BAD_REQUEST, "Missing 'domain' parameter.");
        }

        let domain = domain.unwrap();
        if domain.trim().is_empty() {
            return API::response_error(StatusCode::BAD_REQUEST, "Domain cannot be empty.");
        }

        let clear_cache = match API::params_get_value::<String>(&params, "clear_cache") {
            Some(v) => v == "1" || v.eq_ignore_ascii_case("true"),
            None => false,
        };
        let query_all_servers = match API::params_get_value::<String>(&params, "query_all_servers") {
            Some(v) => v == "1" || v.eq_ignore_ascii_case("true"),
            None => false,
        };
        /* Backward compatibility: the frontend always sends trace=1. Both
         * parameter sets go through dns_server_trace_domain(); the static
         * resolve path was removed as dead code. */
        let _trace = match API::params_get_value::<String>(&params, "trace") {
            Some(v) => v == "1" || v.eq_ignore_ascii_case("true"),
            None => false,
        };

        // Record type: name (A, AAAA, MX, ...) or numeric type id, default A.
        let qtype: i32 = match API::params_get_value::<String>(&params, "qtype") {
            Some(v) => match v.to_uppercase().as_str() {
                "A" => 1,
                "NS" => 2,
                "CNAME" => 5,
                "SOA" => 6,
                "PTR" => 12,
                "MX" => 15,
                "TXT" => 16,
                "AAAA" => 28,
                "SRV" => 33,
                "HTTPS" => 65,
                _ => v.parse::<i32>().unwrap_or(1),
            },
            None => 1,
        };

        let ret = API::call_blocking(this, move || {
            smartdns::trace_domain_chain(&domain, clear_cache, query_all_servers, qtype)
        })
        .await;

        if let Err(e) = ret {
            return API::response_error(
                StatusCode::INTERNAL_SERVER_ERROR,
                e.to_string().as_str(),
            );
        }

        let ret = ret.unwrap();
        if let Err(e) = ret {
            return API::response_error(
                StatusCode::INTERNAL_SERVER_ERROR,
                e.as_str(),
            );
        }

        let chain = ret.unwrap();
        API::response_build(StatusCode::OK, chain.to_string())
    }

    async fn call_blocking<F, R>(
        this: Arc<HttpServer>,
        func: F,
    ) -> Result<R, Box<dyn std::error::Error + Send>>
    where
        F: FnOnce() -> R + Send + 'static,
        R: Send + 'static,
    {
        let rt = this.get_data_server().get_plugin().unwrap().get_runtime();

        let ret = rt.spawn_blocking(move || -> R {
            return func();
        });

        let ret = ret.await;
        if ret.is_err() {
            return Err(Box::new(ret.err().unwrap()));
        }

        let ret = ret.unwrap();

        return Ok(ret);
    }
}
