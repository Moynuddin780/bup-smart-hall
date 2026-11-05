"""Shared, rarely-changing constants (halls, roles, meals)."""

HALLS = {
    'male':   {'name': 'Male Hall',   'short': 'Male Hall',   'prefix': 'M', 'icon': 'fa-mars',  'color': '#1565C0'},
    'female': {'name': 'Female Hall', 'short': 'Female Hall', 'prefix': 'F', 'icon': 'fa-venus', 'color': '#AD1457'},
}

ROLES = {
    'superadmin':  {'label': 'Super Admin',      'icon': 'fa-crown',          'hall_bound': False},
    'admin':       {'label': 'Hall Admin',       'icon': 'fa-user-shield',    'hall_bound': True},
    'provost':     {'label': 'Provost',          'icon': 'fa-graduation-cap', 'hall_bound': True},
    'registrar':   {'label': 'Registrar',        'icon': 'fa-building-columns', 'hall_bound': False},
    'cook':        {'label': 'Cook',             'icon': 'fa-kitchen-set',    'hall_bound': True},
    'distributor': {'label': 'Meal Distributor', 'icon': 'fa-bowl-food',      'hall_bound': True},
    'student':     {'label': 'Student',          'icon': 'fa-user-graduate',  'hall_bound': True},
}
STAFF_ROLES = ['admin', 'provost', 'registrar', 'cook', 'distributor']
MONITOR_ROLES = ('superadmin', 'admin', 'provost', 'registrar')

MEALS = {
    'breakfast': {'label': 'Breakfast', 'emoji': '☀️', 'icon': 'fa-mug-hot'},
    'lunch':     {'label': 'Lunch',     'emoji': '🍛', 'icon': 'fa-bowl-rice'},
    'dinner':    {'label': 'Dinner',    'emoji': '🌙', 'icon': 'fa-moon'},
}
MEAL_KEYS = list(MEALS.keys())

MEAL_STATUS = {
    'ate_in_dining': {'label': 'Served',         'badge': 'success'},
    'took_away':     {'label': 'Served (late)',  'badge': 'warning'},
    'unauthorized':  {'label': 'Extra (meal off)', 'badge': 'danger'},
}

FACULTIES = [
    'Faculty of Science & Technology (FST)',
    'Faculty of Business Studies (FBS)',
    'Faculty of Security & Strategic Studies (FSSS)',
    'Faculty of Arts & Social Sciences (FASS)',
    'Faculty of Medical Studies (FMS)',
]

BLOOD_GROUPS = ['A+', 'A-', 'B+', 'B-', 'AB+', 'AB-', 'O+', 'O-']

ALLOWED_IMG = {'jpg', 'jpeg', 'png', 'bmp', 'webp'}

# ── complaints ──
COMPLAINT_CATEGORIES = {
    'room':        {'label': 'Room & furniture',      'icon': 'fa-bed'},
    'electricity': {'label': 'Electricity, fan, light', 'icon': 'fa-bolt'},
    'water':       {'label': 'Water & washroom',      'icon': 'fa-faucet-drip'},
    'internet':    {'label': 'Wi-Fi / internet',      'icon': 'fa-wifi'},
    'cleanliness': {'label': 'Cleanliness',           'icon': 'fa-broom'},
    'food':        {'label': 'Dining & food',         'icon': 'fa-utensils'},
    'security':    {'label': 'Security & gate',       'icon': 'fa-shield-halved'},
    'health':      {'label': 'Health & medical',      'icon': 'fa-kit-medical'},
    'conduct':     {'label': 'Ragging / misconduct',  'icon': 'fa-user-slash'},
    'other':       {'label': 'Other',                 'icon': 'fa-circle-question'},
}
COMPLAINT_STATUS = {
    'pending':     {'label': 'Pending',    'badge': 'b-warn', 'icon': 'fa-hourglass-half'},
    'in_progress': {'label': 'In process', 'badge': 'b-navy', 'icon': 'fa-screwdriver-wrench'},
    'resolved':    {'label': 'Solved',     'badge': 'b-ok',   'icon': 'fa-circle-check'},
    'rejected':    {'label': 'Closed',     'badge': 'b-mute', 'icon': 'fa-circle-xmark'},
}
COMPLAINT_PRIORITY = {
    'normal': {'label': 'Normal', 'badge': 'b-mute'},
    'high':   {'label': 'High',   'badge': 'b-warn'},
    'urgent': {'label': 'Urgent', 'badge': 'b-bad'},
}
COMPLAINT_OVERDUE_DAYS = 3      # pending longer than this is flagged
COMPLAINT_REOPEN_DAYS = 7       # a student may reopen a solved complaint within this window

# ── notice board ──
NOTICE_CATEGORIES = {
    'general':  {'label': 'General',          'icon': 'fa-bullhorn',      'badge': 'b-navy'},
    'event':    {'label': 'Program / event',  'icon': 'fa-calendar-day', 'badge': 'b-gold'},
    'meal':     {'label': 'Dining',           'icon': 'fa-utensils',      'badge': 'b-lunch'},
    'academic': {'label': 'Academic',         'icon': 'fa-book-open',     'badge': 'b-dinner'},
    'urgent':   {'label': 'Urgent',           'icon': 'fa-triangle-exclamation', 'badge': 'b-bad'},
}
ALLOWED_ATTACH = ALLOWED_IMG | {'pdf'}

# ── meal billing ──
# Where a bazar/expense entry is charged. Bulk stock (rice, oil, gas, staff) goes to 'month'
# so one big purchase does not make a single day's meals expensive.
EXPENSE_SCOPES = {
    'breakfast': {'label': 'Breakfast',     'hint': "only that day's breakfast"},
    'lunch':     {'label': 'Lunch',         'hint': "only that day's lunch"},
    'dinner':    {'label': 'Dinner',        'hint': "only that day's dinner"},
    'day':       {'label': 'Whole day',     'hint': 'shared by all meals of that day'},
    'month':     {'label': 'Whole month',   'hint': 'bulk stock, gas, staff — shared by every meal of the month'},
}
PAYMENT_METHODS = {'cash': 'Cash', 'bkash': 'bKash', 'nagad': 'Nagad', 'rocket': 'Rocket', 'bank': 'Bank'}
