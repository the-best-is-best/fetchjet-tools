//! Pure committed-navigation model, ported from the verified `policy_v2.h`.
//!
//! A command only records a pending action; the visible document (current
//! URL, history cursor, document generation) changes exclusively in `commit`,
//! after a correlated successful top-level navigation with a bound navigation
//! id and the exact expected target URL. Nothing is updated optimistically.

use crate::contract::{Command, Message, Status, validate};
use crate::origin::{valid_selection, valid_url};

pub const HISTORY_CAP: usize = 64;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Phase {
    Idle,
    Navigating,
    Selecting,
    Terminal,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Pending {
    None,
    Navigate,
    Back,
    Forward,
    Reload,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Result {
    pub status: Status,
    pub request_id: u64,
    pub reply_to: u64,
    pub cancel_required: bool,
    pub hide_allowed: bool,
    pub handoff_allowed: bool,
}

impl Result {
    fn new(status: Status, request_id: u64) -> Self {
        Self {
            status,
            request_id,
            reply_to: 0,
            cancel_required: false,
            hide_allowed: false,
            handoff_allowed: false,
        }
    }
}

pub struct Browser {
    current_origin: String,
    current_url: String,
    history: Vec<String>,
    cursor: usize,
    generation: u64,
    last_id: u64,
    outstanding: u64,
    phase: Phase,
    pending: Pending,
    pending_target: String,
    pending_navigation: u64,
    initial: bool,
    handoff_pending: bool,
    handoff_id: u64,
    handoff_generation: u64,
    handoff_origin: String,
    handoff_selection: String,
    /// `Some(origin)` only in test-only fixture mode; production `new` leaves
    /// this `None` and uses the strict `origin()` lock for every URL check.
    fixture_origin: Option<String>,
}

impl Browser {
    fn url_allowed(&self, url: &str) -> bool {
        match &self.fixture_origin {
            Some(site) => {
                url.len() <= crate::origin::CAPACITY
                    && url.starts_with(site.as_str())
                    && url.bytes().all(|c| c > 32 && c < 127)
            }
            None => valid_url(url, &self.current_origin),
        }
    }

    /// Test-only constructor for the synthetic fixture harness. Accepts a
    /// synthetic origin (`https://fixture.localhost` or `fixture://localhost`)
    /// that the production `origin()` lock deliberately rejects. Never call
    /// this from production code paths.
    #[cfg(feature = "fixture")]
    pub fn for_fixture(origin_value: &str, initial_url: &str) -> Self {
        let mut browser = Self::new("");
        browser.fixture_origin = Some(origin_value.to_string());
        browser.current_origin = origin_value.to_string();
        browser.phase = Phase::Idle;
        browser.initial = true;
        if !browser.url_allowed(initial_url) {
            browser.terminate();
        }
        browser
    }

    pub fn new(initial_url: &str) -> Self {
        let mut browser = Self {
            current_origin: String::new(),
            current_url: String::new(),
            history: Vec::new(),
            cursor: 0,
            generation: 0,
            last_id: 0,
            outstanding: 0,
            phase: Phase::Idle,
            pending: Pending::None,
            pending_target: String::new(),
            pending_navigation: 0,
            initial: true,
            handoff_pending: false,
            handoff_id: 0,
            handoff_generation: 0,
            handoff_origin: String::new(),
            handoff_selection: String::new(),
            fixture_origin: None,
        };
        let site = crate::origin::origin(initial_url);
        if site.is_empty() || !valid_url(initial_url, &site) {
            browser.terminate();
            return browser;
        }
        browser.current_origin = site;
        browser
    }

    pub fn current_origin(&self) -> &str {
        &self.current_origin
    }
    pub fn current_url(&self) -> &str {
        &self.current_url
    }
    pub fn phase(&self) -> Phase {
        self.phase
    }
    pub fn outstanding(&self) -> u64 {
        self.outstanding
    }
    pub fn last_request_id(&self) -> u64 {
        self.last_id
    }
    pub fn history_size(&self) -> usize {
        self.history.len()
    }
    pub fn document_generation(&self) -> u64 {
        self.generation
    }
    pub fn has_committed_document(&self) -> bool {
        self.generation != 0
    }
    pub fn pending_kind(&self) -> Pending {
        self.pending
    }
    pub fn pending_target(&self) -> &str {
        &self.pending_target
    }
    pub fn pending_navigation(&self) -> u64 {
        self.pending_navigation
    }

    fn normalized(url: &str, site: &str) -> String {
        let mut value = url.to_string();
        if value.len() == site.len() {
            value.push('/');
        }
        value
    }

    fn clear_selection(&mut self) {
        self.handoff_pending = false;
        self.handoff_id = 0;
        self.handoff_generation = 0;
        self.handoff_origin.clear();
        self.handoff_selection.clear();
    }

    fn clear_pending(&mut self) {
        self.outstanding = 0;
        self.pending = Pending::None;
        self.pending_target.clear();
        self.pending_navigation = 0;
        self.clear_selection();
        if self.phase != Phase::Terminal {
            self.phase = Phase::Idle;
        }
    }

    fn terminate(&mut self) {
        self.phase = Phase::Terminal;
        self.clear_pending();
    }

    fn push_history(&mut self, url: &str) {
        if !self.history.is_empty() {
            self.history.truncate(self.cursor + 1);
        }
        self.history.push(url.to_string());
        if self.history.len() > HISTORY_CAP {
            self.history.remove(0);
        }
        self.cursor = self.history.len() - 1;
    }

    fn begin_pending(&mut self, id: u64, kind: Pending, target: String) -> Result {
        self.last_id = id;
        self.outstanding = id;
        self.pending = kind;
        self.pending_target = target;
        self.pending_navigation = 0;
        self.clear_selection();
        self.phase = Phase::Navigating;
        Result::new(Status::Ok, id)
    }

    pub fn submit(&mut self, request: &Message, user_gesture: bool) -> Result {
        if self.phase == Phase::Terminal {
            return Result::new(Status::Failed, request.request_id);
        }
        if !validate(request, false) {
            return Result::new(Status::Rejected, request.request_id);
        }
        if self.last_id == u64::MAX {
            self.terminate();
            return Result::new(Status::Failed, request.request_id);
        }
        if request.request_id <= self.last_id {
            let status = if request.request_id == self.last_id {
                Status::Duplicate
            } else {
                Status::Stale
            };
            return Result::new(status, request.request_id);
        }

        if request.command == Command::Cancel {
            self.last_id = request.request_id;
            self.terminate();
            return Result::new(Status::Cancelled, request.request_id);
        }

        if request.command == Command::Stop {
            if self.phase != Phase::Navigating || self.outstanding == 0 {
                return Result::new(Status::Rejected, request.request_id);
            }
            self.last_id = request.request_id;
            self.clear_pending();
            return Result::new(Status::Cancelled, request.request_id);
        }

        if self.outstanding != 0 {
            return Result::new(Status::Busy, request.request_id);
        }

        match request.command {
            Command::Navigate => {
                if request.origin != self.current_origin || !self.url_allowed(&request.url) {
                    return Result::new(Status::Rejected, request.request_id);
                }
                if !self.initial && !user_gesture {
                    return Result::new(Status::Rejected, request.request_id);
                }
                let target = Self::normalized(&request.url, &self.current_origin);
                self.initial = false;
                self.begin_pending(request.request_id, Pending::Navigate, target)
            }
            Command::Back => {
                if self.cursor == 0 {
                    return Result::new(Status::Rejected, request.request_id);
                }
                let target = self.history[self.cursor - 1].clone();
                self.begin_pending(request.request_id, Pending::Back, target)
            }
            Command::Forward => {
                if self.cursor + 1 >= self.history.len() {
                    return Result::new(Status::Rejected, request.request_id);
                }
                let target = self.history[self.cursor + 1].clone();
                self.begin_pending(request.request_id, Pending::Forward, target)
            }
            Command::Reload => {
                if self.current_url.is_empty() {
                    return Result::new(Status::Rejected, request.request_id);
                }
                let target = self.current_url.clone();
                self.begin_pending(request.request_id, Pending::Reload, target)
            }
            Command::Select => {
                if self.phase != Phase::Idle {
                    return Result::new(Status::Rejected, request.request_id);
                }
                if request.origin != self.current_origin
                    || !valid_selection(&request.selection)
                    || self.generation == 0
                {
                    return Result::new(Status::Rejected, request.request_id);
                }
                self.last_id = request.request_id;
                self.outstanding = request.request_id;
                self.handoff_pending = true;
                self.handoff_id = request.request_id;
                self.handoff_generation = self.generation;
                self.handoff_origin = request.origin.clone();
                self.handoff_selection = request.selection.clone();
                self.phase = Phase::Selecting;
                Result::new(Status::Offer, request.request_id)
            }
            Command::Stop | Command::Cancel => Result::new(Status::Unsupported, request.request_id),
        }
    }

    /// Binds the engine navigation id to the single pending navigation.
    pub fn bind_navigation(&mut self, request_id: u64, navigation_id: u64) -> Result {
        if self.phase == Phase::Terminal {
            return Result::new(Status::Failed, request_id);
        }
        if self.phase != Phase::Navigating
            || self.outstanding == 0
            || request_id != self.outstanding
            || self.pending == Pending::None
        {
            return Result::new(Status::Stale, request_id);
        }
        if navigation_id == 0 {
            return Result::new(Status::Rejected, request_id);
        }
        if self.pending_navigation != 0 {
            let status = if self.pending_navigation == navigation_id {
                Status::Duplicate
            } else {
                Status::Rejected
            };
            return Result::new(status, request_id);
        }
        self.pending_navigation = navigation_id;
        Result::new(Status::Ok, request_id)
    }

    /// Commits the pending navigation as the visible document. Requires the
    /// bound navigation id and the exact expected same-origin target URL.
    pub fn commit(&mut self, request_id: u64, navigation_id: u64, committed_url: &str) -> Result {
        if self.phase == Phase::Terminal {
            return Result::new(Status::Failed, request_id);
        }
        if self.phase != Phase::Navigating
            || self.outstanding == 0
            || request_id != self.outstanding
            || self.pending == Pending::None
            || self.pending_navigation == 0
            || navigation_id != self.pending_navigation
        {
            return Result::new(Status::Stale, request_id);
        }
        if !self.url_allowed(committed_url) || committed_url != self.pending_target {
            self.clear_pending();
            return Result::new(Status::Rejected, request_id);
        }
        if self.generation == u64::MAX {
            self.terminate();
            return Result::new(Status::Failed, request_id);
        }
        match self.pending {
            Pending::Navigate => self.push_history(committed_url),
            Pending::Back => self.cursor -= 1,
            Pending::Forward => self.cursor += 1,
            Pending::Reload | Pending::None => {}
        }
        self.current_url = committed_url.to_string();
        self.generation += 1;
        self.clear_pending();
        Result::new(Status::Ok, request_id)
    }

    /// Records a failed or abandoned pending navigation without touching the
    /// visible document, history cursor or generation.
    pub fn fail_pending(&mut self, request_id: u64, navigation_id: u64) -> Result {
        if self.phase == Phase::Terminal {
            return Result::new(Status::Failed, request_id);
        }
        if self.phase != Phase::Navigating
            || self.outstanding == 0
            || request_id != self.outstanding
            || self.pending == Pending::None
        {
            return Result::new(Status::Stale, request_id);
        }
        if navigation_id != 0
            && self.pending_navigation != 0
            && navigation_id != self.pending_navigation
        {
            return Result::new(Status::Stale, request_id);
        }
        self.clear_pending();
        Result::new(Status::Failed, request_id)
    }

    pub fn redirect(&mut self, id: u64, _target: &str) -> Result {
        if self.phase == Phase::Terminal {
            return Result::new(Status::Failed, id);
        }
        if self.phase != Phase::Navigating
            || self.outstanding == 0
            || id != self.outstanding
            || self.pending == Pending::None
        {
            return Result::new(Status::Stale, id);
        }
        self.clear_pending();
        Result::new(Status::Rejected, id)
    }

    pub fn take_handoff(&mut self, id: u64, origin_value: &str, selection: &str) -> Option<String> {
        if self.phase != Phase::Selecting
            || !self.handoff_pending
            || self.outstanding == 0
            || id != self.outstanding
            || id != self.handoff_id
            || origin_value != self.current_origin
            || origin_value != self.handoff_origin
            || selection != self.handoff_selection
            || !valid_selection(selection)
            || self.generation == 0
            || self.generation != self.handoff_generation
        {
            return None;
        }
        let result = std::mem::take(&mut self.handoff_selection);
        self.clear_pending();
        Some(result)
    }

    pub fn download(&mut self, url: &str, cancel_succeeded: bool) -> Result {
        let mut result = Result::new(Status::Failed, 0);
        result.cancel_required = true;
        if self.phase == Phase::Terminal {
            return result;
        }
        if !cancel_succeeded {
            self.terminate();
            return result;
        }
        if !self.url_allowed(url) {
            result.status = Status::Rejected;
            return result;
        }
        result.status = Status::Ok;
        result.hide_allowed = true;
        result.handoff_allowed = self.phase == Phase::Selecting
            && self.handoff_pending
            && self.handoff_origin == self.current_origin
            && url == self.current_url
            && self.generation != 0
            && self.generation == self.handoff_generation;
        result
    }

    pub fn permission_allowed(&self) -> bool {
        false
    }
    pub fn frame_navigation_allowed(&self, _url: &str) -> bool {
        false
    }
    pub fn popup_allowed(&self) -> bool {
        false
    }

    pub fn correlated(request: &Message, reply: &Message) -> bool {
        validate(request, false)
            && validate(reply, true)
            && reply.request_id == request.request_id
            && reply.reply_to == request.request_id
            && reply.command == request.command
            && reply.origin == request.origin
            && reply.url == request.url
            && reply.selection == request.selection
    }
}
